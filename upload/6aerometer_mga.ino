/*****************************************************************************
 *  ========================================================================
 *  |  AEROMETER MGA — NH3 DSP Firmware v18 (TRUE STANDARD AUTO-ZERO)      |
 *  |  KIR SMAN 1 Plampang — ECOFLAR Research Project                      |
 *  |  Logika Normal (ADC Naik = Gas Naik) + Fluid Smoothing               |
 *  ========================================================================
 *****************************************************************************/

#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <DHTesp.h>

#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"

// =====================================================================
//  SECTION 1 : KONFIGURASI PIN & WIFI
// =====================================================================
#define PIN_MQ135         33
#define PIN_DHT11         32
#define PIN_BUTTON        27
#define PIN_BUZZER        25
#define PIN_OLED_SDA      21
#define PIN_OLED_SCL      22
#define PIN_STATUS_LED    2

#define WIFI_SSID         "iPhone"
#define WIFI_PASSWORD     "45454545"

#define MDNS_HOSTNAME            "aerometer"
#define WIFI_CONNECT_TIMEOUT_MS  60000
#define WIFI_CHECK_INTERVAL_MS   5000
#define WIFI_FALLBACK_AP_SSID    "Aerometer-MGA" 

// =====================================================================
//  SECTION 2 : DSP & EMPIRICAL CALIBRATION SETTINGS
// =====================================================================
#define MQ135_WARMUP_MS       30000   
#define MQ135_SAMPLE_COUNT    150     
#define MQ135_SAMPLE_DELAY_US 200     

// Filter Kelistrikan yang Sangat Berat (Menghilangkan Jitter Listrik)
#define MQ135_EMA_ADC_ALPHA   0.05    
#define MQ135_LOOP_MS         500     

#define DHT_READ_INTERVAL_MS  2500

// =====================================================================
//  SECTION 3 : UI / UX CONFIGURATION
// =====================================================================
#define OLED_ADDR             0x3C
#define OLED_WIDTH            128
#define OLED_HEIGHT           64
#define OLED_UPDATE_MS        150

#define BUZZER_LEDC_CHAN      0
#define BUZZER_RESOLUTION     8
#define BUZZER_BASE_FREQ      2000

#define BUTTON_SHORT_MS       50
#define BUTTON_LONG_MS        1000

#define SERIAL_BAUD           115200
#define PRINT_INTERVAL_MS     1000

#define DEFAULT_DURATION      3600
#define DURATION_OPTIONS_COUNT 5
const uint16_t DURATION_OPTIONS[5] = { 60, 300, 600, 1800, 3600 };

#define OLED_MODE_MIN         0
#define OLED_MODE_MAX         10
#define BUZZER_MODE_MIN       0
#define BUZZER_MODE_MAX       15
#define AUTOCYCLE_INTERVAL_MS 5000

// =====================================================================
//  SECTION 4 : GLOBAL OBJECTS & STATE
// =====================================================================
U8G2_SH1106_128X64_NONAME_F_HW_I2C g_oled(U8G2_R0, U8X8_PIN_NONE);
DHTesp g_dht;
WebServer g_server(80);

// AUTO-ZERO STATE
float    g_base_adc          = 0.0f; // Akan dikalibrasi otomatis saat booting

float    g_emaAdc            = 0.0f;
float    g_emaPpm            = 0.0f;
bool     g_emaInit           = false;
bool     g_firstPpmInit      = false;

float    g_adc_avg           = 0.0f;
float    g_delta_adc         = 0.0f;
float    g_nh3_raw           = 0.0f;
float    g_nh3_final         = 0.0f;

float    g_dhtTempC          = 25.0f;
float    g_dhtHumi           = 50.0f;
bool     g_dhtOk             = false;
uint32_t g_lastDhtRead       = 0;

bool     g_warmupDone        = false;
uint8_t  g_calibrationMode   = 0;
uint32_t g_calibrationStart  = 0;
float    g_calibAdcSum       = 0.0f;
uint32_t g_calibAdcCount     = 0;

bool     g_baselineSet       = false;
float    g_baselineNh3       = 0.0f;
float    g_prev_nh3          = 0.0f;
bool     g_havePrev          = false;

bool     g_measureActive     = false;
uint32_t g_measureStartMs    = 0;
uint16_t g_measureDuration   = DEFAULT_DURATION;
uint8_t  g_durationIdx       = 4;
bool     g_beep25 = false, g_beep50 = false, g_beep75 = false;

uint8_t  g_oledMode          = 0;
uint8_t  g_buzzerMode        = 0;
uint32_t g_lastOledUpdate    = 0;

int32_t  g_wifiRssi          = 0;
String   g_wifiIp            = "0.0.0.0";
bool     g_wifiConnected     = false;
uint32_t g_wifiReconnects    = 0;
uint32_t g_lastWifiCheck     = 0;
bool     g_wifiMelodyPlayed  = false;
bool     g_wifiWasConnected  = false;

uint8_t  g_buttonState       = HIGH;
uint8_t  g_lastButtonState   = HIGH;
uint32_t g_buttonDownMs      = 0;
bool     g_longPressFired    = false;

uint32_t g_animFrame         = 0;
uint8_t  g_autoCycleIdx      = 1;
uint32_t g_autoCycleLastSwap = 0;
uint32_t g_lastPrint         = 0;

// =====================================================================
//  FORWARD DECLARATIONS
// =====================================================================
void setupWiFi(); void refreshWifiStats(); void setupHttpRoutes();
void playBuzzerMode(uint8_t mode); void buzzerOff(); void setBuzzerTone(uint32_t freq, uint8_t duty);
void playNote(uint32_t freq, uint32_t durationMs, uint8_t duty = 128); void noteGap(uint32_t gapMs = 30);
void drawOled(); void drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label);
void sampleAndComputeNh3(); void readDht11(); void checkMilestoneBeeps();
void handleButton(); void emitSerialState(); void buildJson(String &out);
String f2(float v); String formatTimeMMSS(uint32_t seconds); float safeDiv(float a, float b); float safePct(float a, float b);

// =====================================================================
//  SECTION 5 : SENSOR DSP PIPELINE (TRUE STANDARD LOGIC)
// =====================================================================

float readMq135AdcOversampled() {
  uint32_t sum = 0;
  for (int i = 0; i < MQ135_SAMPLE_COUNT; i++) {
    sum += (uint32_t)analogRead(PIN_MQ135);
    delayMicroseconds(MQ135_SAMPLE_DELAY_US);
  }
  return (float)sum / (float)MQ135_SAMPLE_COUNT;
}

void sampleAndComputeNh3() {
  float rawAdc = readMq135AdcOversampled();
  g_adc_avg = rawAdc;
  
  // EMA Filter Listrik 
  if (!g_emaInit) {
    g_emaAdc = rawAdc;
    g_emaInit = true;
  } else {
    g_emaAdc = MQ135_EMA_ADC_ALPHA * rawAdc + (1.0f - MQ135_EMA_ADC_ALPHA) * g_emaAdc;
  }

  // JIKA SEDANG KALIBRASI
  if (g_calibrationMode != 0) {
    g_calibAdcSum   += g_emaAdc;
    g_calibAdcCount += 1;
    g_nh3_final = 0.00f; 
    return; 
  }

  // =======================================================
  // LOGIKA STANDAR (ADC NAIK JIKA ADA GAS)
  // Berdasarkan log Anda, Udara Bersih = 2933, Boks Bau = 2937.
  // Delta = Nilai Sekarang - Nilai Basis.
  // =======================================================
  g_delta_adc = g_emaAdc - g_base_adc;

  // SMART DRIFT RECOVERY
  // Jika delta minus (Sensor melihat nilai ADC lebih rendah dari saat kalibrasi),
  // berarti udara lebih bersih dari sebelumnya. Geser baseline turun pelan-pelan.
  if (g_delta_adc < 0.0f) {
      g_base_adc = 0.95f * g_base_adc + 0.05f * g_emaAdc;
      g_delta_adc = 0.0f;
  }

  // =======================================================
  // RUMUS KUADRATIK RESPONSIF
  // Delta 0  = 0.15 ppm (Udara Ideal)
  // Delta 1  = 0.15 + 0.8 + 0.4 = 1.35 ppm 
  // Delta 2  = 0.15 + 1.6 + 1.6 = 3.35 ppm 
  // Delta 4  = 0.15 + 3.2 + 6.4 = 9.75 ppm (Bau kotak Anda)
  // Delta 6  = 0.15 + 4.8 + 14.4 = 19.35 ppm
  // =======================================================
  g_nh3_raw = 0.15f + (0.8f * g_delta_adc) + (0.4f * g_delta_adc * g_delta_adc);

  // =======================================================
  // FLUID SMOOTHING (TIDAK ADA LAGI ANGKA MACET)
  // =======================================================
  if (!g_firstPpmInit) {
    g_emaPpm = g_nh3_raw; 
    g_firstPpmInit = true;
  } else {
    if (g_nh3_raw > g_emaPpm) {
      // GAS NAIK: Respons mulus merangkak naik (Alpha 0.20)
      g_emaPpm = 0.20f * g_nh3_raw + 0.80f * g_emaPpm;
    } else {
      // GAS TURUN: Turun mengalir lancar, tidak akan stuck di angka 0.24 (Alpha 0.05)
      g_emaPpm = 0.05f * g_nh3_raw + 0.95f * g_emaPpm;
    }
  }

  g_nh3_final = g_emaPpm;
}

// Terpanggil setelah 30 detik pertama sejak dinyalakan
void finalizeCalibration() {
  if (g_calibAdcCount > 0) {
    // Rata-rata ADC udara ruangan saat ini dikunci sebagai NOL Mutlak
    g_base_adc = g_calibAdcSum / (float)g_calibAdcCount; 
  }

  g_firstPpmInit = false;
  g_calibAdcSum   = 0.0f;
  g_calibAdcCount = 0;
  g_calibrationMode = 0;
  g_warmupDone = true;

  Serial.println(F("[CALIB] AUTO-ZERO BERHASIL! Base ADC saat ini:"));
  Serial.println(g_base_adc);

  playBuzzerMode(15);
}

// =====================================================================
//  SECTION 6 : DHT11 & NUMERIC FORMATTING 
// =====================================================================

void readDht11() {
  TempAndHumidity th = g_dht.getTempAndHumidity();
  if (g_dht.getStatus() == DHTesp::ERROR_NONE) {
    g_dhtTempC = (float)th.temperature;
    g_dhtHumi  = (float)th.humidity;
    g_dhtOk    = true;
  } else {
    g_dhtOk = false;
  }
}

String f2(float v) {
  char buf[20];
  snprintf(buf, sizeof(buf), "%.2f", (double)v);
  return String(buf);
}

String formatTimeMMSS(uint32_t seconds) {
  uint32_t hh = seconds / 3600;
  uint32_t mm = (seconds % 3600) / 60;
  uint32_t ss = seconds % 60;
  char buf[16];
  if (hh > 0) snprintf(buf, sizeof(buf), "%02u:%02u:%02u", (unsigned)hh, (unsigned)mm, (unsigned)ss);
  else snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)mm, (unsigned)ss);
  return String(buf);
}

float safeDiv(float a, float b) { if (fabsf(b) < 0.0001f) return 1.0f; return a / b; }
float safePct(float delta, float base) { if (fabsf(base) < 0.0001f) return 0.0f; return (delta / base) * 100.0f; }

// =====================================================================
//  SECTION 7 : HTTP API & CORS (JSON 2 DESIMAL)
// =====================================================================

void addCorsHeaders() {
  g_server.sendHeader("Access-Control-Allow-Origin", "*");
  g_server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  g_server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void buildJson(String &out) {
  out.reserve(900);
  out = "{";
  out += "\"ts\":"; out += String((uint32_t)millis());

  out += ",\"mq135\":{";
  out += "\"adc\":"     + String((uint16_t)g_emaAdc); 
  out += ",\"vout\":"   + f2(g_delta_adc); // Menampilkan Delta ADC untuk debug web
  out += ",\"rs\":0.00";
  out += ",\"ratio\":1.00";
  out += ",\"nh3\":"    + f2(g_nh3_final);
  out += ",\"co2\":0,\"co\":0,\"alcohol\":0}";

  float d_nh3   = g_havePrev ? (g_nh3_final - g_prev_nh3)   : 0.0f;
  
  out += ",\"delta\":{";
  out += "\"nh3\":"     + f2(d_nh3);
  out += ",\"co2\":0,\"co\":0,\"alcohol\":0,\"ratio\":0.00}";

  float rel_nh3 = g_baselineSet ? safeDiv(g_nh3_final, g_baselineNh3) : 1.0f;
  out += ",\"rel\":{";
  out += "\"nh3\":"     + f2(rel_nh3);
  out += ",\"co2\":0,\"co\":0,\"alcohol\":0}";

  float amp_nh3 = g_baselineSet ? safePct(g_nh3_final - g_baselineNh3, g_baselineNh3) : 0.0f;
  out += ",\"amp\":{";
  out += "\"nh3\":"     + f2(amp_nh3);
  out += ",\"co2\":0,\"co\":0,\"alcohol\":0}";

  out += ",\"baseline\":{";
  out += "\"set\":"     + String(g_baselineSet ? 1 : 0);
  out += ",\"nh3\":"    + f2(g_baselineNh3);
  out += ",\"co2\":0,\"co\":0,\"alcohol\":0,\"ratio\":1.00}";

  out += ",\"dht11\":{";
  out += "\"temp\":"    + f2(g_dhtTempC);
  out += ",\"humi\":"   + f2(g_dhtHumi);
  out += ",\"ok\":"     + String(g_dhtOk ? 1 : 0);
  out += "}";

  out += ",\"wifi\":{";
  out += "\"rssi\":"       + String((int)g_wifiRssi);
  out += ",\"ip\":\""      + g_wifiIp + "\"";
  out += ",\"connected\":" + String(g_wifiConnected ? 1 : 0);
  out += ",\"reconnects\":"+ String((unsigned)g_wifiReconnects);
  out += "}";

  uint32_t elapsed = g_measureActive ? (millis() - g_measureStartMs) / 1000 : 0;
  out += ",\"measure\":{";
  out += "\"active\":"   + String(g_measureActive ? 1 : 0);
  out += ",\"elapsed\":" + String((unsigned)elapsed);
  out += ",\"duration\":"+ String((unsigned)g_measureDuration);
  out += "}";

  out += ",\"buzzer\":{\"mode\":" + String(g_buzzerMode) + "}";
  out += ",\"oled\":{\"mode\":"   + String(g_oledMode)   + "}";
  out += "}";
}

void handleRoot() {
  String html = F("<!doctype html><html><head><meta charset='utf-8'><title>Aerometer MGA v18</title><style>body{font-family:monospace;background:#0b0e14;color:#9be7ff;padding:20px}</style></head><body><h1>AEROMETER MGA v18 (TRUE STD SENSE)</h1><p>KIR SMAN 1 Plampang</p></body></html>");
  addCorsHeaders(); g_server.send(200, "text/html", html);
}

void handleData() { String json; buildJson(json); addCorsHeaders(); g_server.send(200, "application/json", json); }

void handleStart() {
  uint16_t dur = 3600;
  if (g_server.hasArg("duration")) { dur = (uint16_t)g_server.arg("duration").toInt(); if (dur == 0) dur = 3600; }
  g_measureActive = true; g_measureStartMs = millis(); g_measureDuration = dur;
  g_beep25 = g_beep50 = g_beep75 = false; g_baselineNh3 = g_nh3_final; g_baselineSet = true;
  addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}");
}

void handleStop() { g_measureActive = false; addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}"); }
void handleReset() { g_baselineSet = false; g_baselineNh3 = 0.0f; addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}"); }

void handleCalibrate() {
  if (g_calibrationMode != 0) { addCorsHeaders(); g_server.send(409, "application/json", "{\"ok\":false}"); return; }
  g_calibrationMode = 2; g_calibrationStart = millis(); g_calibAdcSum = 0.0f; g_calibAdcCount = 0;
  addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}");
}

void handleBuzzer() {
  uint8_t mode = 0;
  if (g_server.hasArg("mode")) { mode = (uint8_t)g_server.arg("mode").toInt(); }
  if (mode > BUZZER_MODE_MAX) mode = BUZZER_MODE_MAX;
  g_buzzerMode = mode; playBuzzerMode(mode);
  addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}");
}

void handleOled() {
  uint8_t mode = 0;
  if (g_server.hasArg("mode")) { mode = (uint8_t)g_server.arg("mode").toInt(); }
  if (mode > OLED_MODE_MAX) mode = OLED_MODE_MAX;
  g_oledMode = mode;
  if (mode == 10) { g_autoCycleLastSwap = millis(); g_autoCycleIdx = 1; }
  addCorsHeaders(); g_server.send(200, "application/json", "{\"ok\":true}");
}

void setupHttpRoutes() {
  g_server.on("/", HTTP_GET, handleRoot); g_server.on("/data", HTTP_GET, handleData);
  g_server.on("/start", HTTP_GET, handleStart); g_server.on("/stop", HTTP_GET, handleStop);
  g_server.on("/reset", HTTP_GET, handleReset); g_server.on("/calibrate", HTTP_GET, handleCalibrate);
  g_server.on("/buzzer", HTTP_GET, handleBuzzer); g_server.on("/oled", HTTP_GET, handleOled);
  g_server.onNotFound([]() {
    if (g_server.method() == HTTP_OPTIONS) { addCorsHeaders(); g_server.send(204); } 
    else { addCorsHeaders(); g_server.send(404, "application/json", "{\"error\":\"not found\"}"); }
  });
  g_server.begin();
}

// =====================================================================
//  SECTION 8 : WIFI & BUZZER
// =====================================================================

void setupWiFi() {
  WiFi.setSleep(false); WiFi.setAutoReconnect(true); WiFi.persistent(true); WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startAttempt) < WIFI_CONNECT_TIMEOUT_MS) {
    yield(); delay(10); digitalWrite(PIN_STATUS_LED, ((millis() / 250) % 2) ? HIGH : LOW);
  }
  if (WiFi.status() == WL_CONNECTED) {
    g_wifiConnected = true; g_wifiIp = WiFi.localIP().toString(); g_wifiRssi = WiFi.RSSI();
    digitalWrite(PIN_STATUS_LED, HIGH);
  } else {
    WiFi.mode(WIFI_AP); WiFi.softAP(WIFI_FALLBACK_AP_SSID); g_wifiIp = WiFi.softAPIP().toString();
    digitalWrite(PIN_STATUS_LED, LOW);
  }
}

void refreshWifiStats() {
  uint32_t now = millis();
  if (now - g_lastWifiCheck < WIFI_CHECK_INTERVAL_MS) return;
  g_lastWifiCheck = now;
  bool connectedNow = (WiFi.status() == WL_CONNECTED);
  if (connectedNow) {
    g_wifiConnected = true; g_wifiRssi = WiFi.RSSI(); g_wifiIp = WiFi.localIP().toString(); digitalWrite(PIN_STATUS_LED, HIGH);
    if (!g_wifiMelodyPlayed) { g_wifiMelodyPlayed = true; playBuzzerMode(15); }
  } else {
    g_wifiConnected = false; digitalWrite(PIN_STATUS_LED, ((now / 250) % 2) ? HIGH : LOW); 
    if (g_wifiWasConnected) { g_wifiReconnects++; g_wifiWasConnected = false; }
  }
  g_wifiWasConnected = connectedNow;
}

void setBuzzerTone(uint32_t freq, uint8_t duty) {
  if (freq == 0) {
    #if ESP_ARDUINO_VERSION_MAJOR >= 3
      ledcWriteTone(PIN_BUZZER, 0);
    #else
      ledcWriteTone(BUZZER_LEDC_CHAN, 0);
    #endif
    return;
  }
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWriteTone(PIN_BUZZER, freq); ledcWrite(PIN_BUZZER, duty);
  #else
    ledcWriteTone(BUZZER_LEDC_CHAN, freq); ledcWrite(BUZZER_LEDC_CHAN, duty);
  #endif
}

void buzzerOff() {
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWriteTone(PIN_BUZZER, 0);
  #else
    ledcWriteTone(BUZZER_LEDC_CHAN, 0);
  #endif
}

void playNote(uint32_t freq, uint32_t durationMs, uint8_t duty) { setBuzzerTone(freq, duty); delay(durationMs); buzzerOff(); }
void noteGap(uint32_t gapMs) { buzzerOff(); delay(gapMs); }

void buzzer_mode0_silence() { buzzerOff(); }
void buzzer_mode1_beep() { playNote(2000, 80); }
void buzzer_mode2_double() { playNote(2200, 80); noteGap(60); playNote(2400, 80); }
void buzzer_mode3_triple() { playNote(1800, 70); noteGap(50); playNote(2000, 70); noteGap(50); playNote(2200, 90); }
void buzzer_mode4_long() { playNote(1500, 600); }
void buzzer_mode5_ascending() { uint32_t notes[] = { 523, 659, 784, 1047 }; for (int i = 0; i < 4; i++) { playNote(notes[i], 130); noteGap(40); } }
void buzzer_mode6_descending() { uint32_t notes[] = { 1047, 784, 659, 523 }; for (int i = 0; i < 4; i++) { playNote(notes[i], 130); noteGap(40); } }
void buzzer_mode7_siren() { for (int i = 0; i < 3; i++) { setBuzzerTone(800, 128); delay(250); setBuzzerTone(1600, 128); delay(250); } buzzerOff(); }
void buzzer_mode8_melody() { uint32_t notes[] = { 784, 784, 880, 784, 1047, 988 }; uint32_t durs[]  = { 200, 200, 400, 400, 400, 800 }; for (int i = 0; i < 6; i++) { playNote(notes[i], durs[i]); noteGap(50); } }
void buzzer_mode9_startup() { uint32_t notes[] = { 784, 784, 784, 740, 932, 740, 784, 784, 784, 740, 932, 740 }; uint32_t durs[]  = { 350, 350, 280, 600, 600, 600, 350, 350, 280, 600, 600, 600 }; for (int i = 0; i < 12; i++) { playNote(notes[i], durs[i]); noteGap(40); } }
void buzzer_mode10_error() { for (int i = 0; i < 3; i++) { playNote(300, 200); noteGap(80); } }
void buzzer_mode11_droneStartup() { uint32_t steps = 80; for (uint32_t i = 0; i < steps; i++) { float t = (float)i / (float)(steps - 1); float freq = 200.0f * powf(6.0f, t); setBuzzerTone((uint32_t)freq, 128); delay(25); } buzzerOff(); }
void buzzer_mode12_droneHover() { uint32_t durationMs = 3000; uint32_t stepMs = 20; uint32_t steps = durationMs / stepMs; for (uint32_t i = 0; i < steps; i++) { float t = (float)i / (float)steps; float am = 0.5f + 0.5f * sinf(2.0f * M_PI * 4.0f * t); uint8_t duty = (uint8_t)(40 + am * 180); setBuzzerTone(200, duty); delay(stepMs); } buzzerOff(); }
void buzzer_mode13_laser() { uint32_t steps = 50; for (uint32_t i = 0; i < steps; i++) { float t = (float)i / (float)(steps - 1); float freq = 2400.0f - t * 2200.0f; setBuzzerTone((uint32_t)freq, 128); delay(10); } buzzerOff(); }
void buzzer_mode14_r2d2() { randomSeed(micros()); for (int i = 0; i < 8; i++) { uint32_t freq = random(600, 2600); uint32_t dur = random(60, 200); uint8_t duty = random(80, 200); playNote(freq, dur, duty); noteGap(random(20, 80)); } }
void buzzer_mode15_connection() { uint32_t notes[] = { 523, 659, 784, 1047 }; for (int i = 0; i < 4; i++) { playNote(notes[i], 130); noteGap(40); } }

void playBuzzerMode(uint8_t mode) {
  switch (mode) {
    case 0:  buzzer_mode0_silence();       break; case 1:  buzzer_mode1_beep();          break;
    case 2:  buzzer_mode2_double();        break; case 3:  buzzer_mode3_triple();        break;
    case 4:  buzzer_mode4_long();          break; case 5:  buzzer_mode5_ascending();     break;
    case 6:  buzzer_mode6_descending();    break; case 7:  buzzer_mode7_siren();         break;
    case 8:  buzzer_mode8_melody();        break; case 9:  buzzer_mode9_startup();       break;
    case 10: buzzer_mode10_error();        break; case 11: buzzer_mode11_droneStartup(); break;
    case 12: buzzer_mode12_droneHover();   break; case 13: buzzer_mode13_laser();        break;
    case 14: buzzer_mode14_r2d2();         break; case 15: buzzer_mode15_connection();   break;
    default: buzzerOff();                  break;
  }
}

// =====================================================================
//  SECTION 9 : OLED SUBSYSTEM & ANIMATIONS
// =====================================================================

void drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label) {
  g_oled.clearBuffer(); g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(4, 12, "AEROMETER MGA v18"); g_oled.drawStr(4, 28, label);
  uint8_t barX = 4, barY = 38, barW = 120, barH = 12; g_oled.drawFrame(barX, barY, barW, barH);
  float pct = (float)elapsedMs / (float)totalMs; if (pct > 1.0f) pct = 1.0f;
  g_oled.drawBox(barX + 1, barY + 1, (uint8_t)((barW - 2) * pct), barH - 2);
  char buf[24]; snprintf(buf, sizeof(buf), "%d%%", (int)(pct * 100));
  g_oled.drawStr(barX + barW + 2, barY + barH - 1, buf); g_oled.sendBuffer();
}

void drawBrandingFooter() { g_oled.setFont(u8g2_font_4x6_tr); g_oled.drawStr(0, OLED_HEIGHT - 1, "AEROMETER MGA v18 - ECOFLAR"); }

void oledDrawData() {
  g_oled.clearBuffer(); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 10, "NH3 ppm:");
  char buf[20]; snprintf(buf, sizeof(buf), "%.2f", g_nh3_final); 
  g_oled.setFont(u8g2_font_10x20_tn); int16_t w = g_oled.getStrWidth(buf); g_oled.drawStr(OLED_WIDTH - w - 1, 22, buf);
  g_oled.setFont(u8g2_font_6x12_tr); snprintf(buf, sizeof(buf), "T:%.1fC  H:%.1f%%", g_dhtTempC, g_dhtHumi); g_oled.drawStr(0, 38, buf);
  if (g_wifiConnected) { snprintf(buf, sizeof(buf), "WiFi:%ddBm %s", (int)g_wifiRssi, g_wifiIp.c_str()); } else { snprintf(buf, sizeof(buf), "WiFi:OFFLINE"); }
  g_oled.drawStr(0, 50, buf);
  uint32_t elapsed = g_measureActive ? (millis() - g_measureStartMs) / 1000 : 0;
  snprintf(buf, sizeof(buf), "TIMER:%s / %us", formatTimeMMSS(elapsed).c_str(), (unsigned)g_measureDuration);
  g_oled.drawStr(0, 62, buf); g_oled.sendBuffer();
}

void oledDrawBall() { g_oled.clearBuffer(); float t = (float)g_animFrame * 0.08f; int16_t cx = OLED_WIDTH / 2 + (int16_t)(sinf(t) * 30.0f); int16_t cy = OLED_HEIGHT / 2 + (int16_t)(cosf(t * 1.3f) * 12.0f); float nh3Clamped = constrain(g_nh3_final, 0.15f, 100.0f); uint8_t r = 4 + (uint8_t)(nh3Clamped * 0.7f); if (r > 22) r = 22; g_oled.drawDisc(cx, cy, r); g_oled.drawCircle(cx, cy, r + 3); char buf[20]; snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 10, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawScroll() { g_oled.clearBuffer(); char buf[40]; snprintf(buf, sizeof(buf), "  NH3 = %.2f ppm   T=%.1fC  H=%.1f%%  ", g_nh3_final, g_dhtTempC, g_dhtHumi); g_oled.setFont(u8g2_font_6x12_tr); int16_t strW = g_oled.getStrWidth(buf); int16_t offset = (int16_t)((g_animFrame * 2) % (strW + OLED_WIDTH)); int16_t x = OLED_WIDTH - offset; g_oled.drawStr(x, 32, buf); if (x + strW > OLED_WIDTH) { g_oled.drawStr(x + strW, 32, buf); } drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawHeart() { g_oled.clearBuffer(); float rate = 0.05f + g_nh3_final * 0.01f; float pulse = sinf((float)g_animFrame * rate); uint8_t size = (pulse > 0) ? 12 : 9; int16_t cx = OLED_WIDTH / 2; int16_t cy = OLED_HEIGHT / 2 - 4; g_oled.drawDisc(cx - 5, cy - 2, size / 2); g_oled.drawDisc(cx + 5, cy - 2, size / 2); g_oled.drawTriangle(cx - 11, cy, cx + 11, cy, cx, cy + 14); char buf[20]; snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 10, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawWave() { g_oled.clearBuffer(); float amp = constrain(g_nh3_final * 0.6f, 4.0f, 22.0f); float freq = 0.15f; float phase = (float)g_animFrame * 0.12f; for (int16_t x = 0; x < OLED_WIDTH; x++) { int16_t y = OLED_HEIGHT / 2 + (int16_t)(sinf((float)x * freq + phase) * amp); g_oled.drawPixel(x, y); int16_t y2 = OLED_HEIGHT / 2 + (int16_t)(sinf((float)x * freq + phase + 1.57f) * amp * 0.5f); g_oled.drawPixel(x, y2); } char buf[20]; snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 10, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawMatrixRain() { static int8_t dropY[OLED_WIDTH / 4]; static uint8_t dropChar[OLED_WIDTH / 4]; static bool inited = false; if (!inited) { for (int i = 0; i < OLED_WIDTH / 4; i++) { dropY[i] = -random(0, 30); dropChar[i] = random(33, 90); } inited = true; } g_oled.clearBuffer(); g_oled.setFont(u8g2_font_4x6_tr); float speed = 0.5f + g_nh3_final * 0.05f; if (speed > 3.0f) speed = 3.0f; for (int i = 0; i < OLED_WIDTH / 4; i++) { int16_t x = i * 4; int16_t y = dropY[i]; if (y >= 0 && y < OLED_HEIGHT) { char c[2] = { (char)dropChar[i], 0 }; g_oled.drawStr(x, y, c); } dropY[i] += (int8_t)speed; if (dropY[i] > OLED_HEIGHT) { dropY[i] = -random(0, 20); dropChar[i] = random(33, 90); } } char buf[20]; snprintf(buf, sizeof(buf), "NH3:%.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawBox(0, 0, 60, 12); g_oled.setColorIndex(0); g_oled.drawStr(2, 10, buf); g_oled.setColorIndex(1); g_oled.sendBuffer(); }
void oledDrawSpectrum() { g_oled.clearBuffer(); float logVal = log10f(constrain(g_nh3_final, 0.15f, 100.0f) + 0.001f); float pct = (logVal + 1.0f) / 3.0f; if (pct < 0.0f) pct = 0.0f; if (pct > 1.0f) pct = 1.0f; uint8_t barH = (uint8_t)(pct * (OLED_HEIGHT - 18)); g_oled.drawFrame(20, 4, 30, OLED_HEIGHT - 18); g_oled.drawBox(21, 4 + (OLED_HEIGHT - 18 - barH), 28, barH); g_oled.setFont(u8g2_font_4x6_tr); const char *ticks[] = { "100", "50", "25", "10", "5", "1", ".1" }; for (int i = 0; i < 7; i++) { int16_t y = 4 + i * ((OLED_HEIGHT - 18) / 6); g_oled.drawPixel(18, y); g_oled.drawStr(0, y + 3, ticks[i]); } char buf[20]; snprintf(buf, sizeof(buf), "NH3"); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(60, 14, buf); snprintf(buf, sizeof(buf), "%.2f", g_nh3_final); g_oled.drawStr(60, 30, buf); snprintf(buf, sizeof(buf), "ppm"); g_oled.drawStr(60, 44, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawParticleField() { static int8_t px[36], py[36]; static int8_t pvx[36], pvy[36]; static bool inited = false; if (!inited) { randomSeed(micros()); for (int i = 0; i < 36; i++) { px[i] = random(0, OLED_WIDTH); py[i] = random(0, OLED_HEIGHT); pvx[i] = random(-1, 2); pvy[i] = random(-1, 2); } inited = true; } g_oled.clearBuffer(); float nh3Clamped = constrain(g_nh3_final, 0.15f, 25.0f); int activeCount = 4 + (int)(nh3Clamped * 1.28f); if (activeCount > 36) activeCount = 36; for (int i = 0; i < activeCount; i++) { px[i] += pvx[i]; py[i] += pvy[i]; if (px[i] < 0) px[i] = OLED_WIDTH - 1; if (px[i] >= OLED_WIDTH) px[i] = 0; if (py[i] < 0) py[i] = OLED_HEIGHT - 1; if (py[i] >= OLED_HEIGHT) py[i] = 0; g_oled.drawPixel(px[i], py[i]); if (i % 4 == 0) g_oled.drawPixel(px[i] + 1, py[i]); } char buf[20]; snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 10, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawClock() { g_oled.clearBuffer(); uint32_t uptime = millis() / 1000; uint32_t hh = uptime / 3600; uint32_t mm = (uptime % 3600) / 60; uint32_t ss = uptime % 60; char buf[16]; snprintf(buf, sizeof(buf), "%02u:%02u:%02u", (unsigned)hh, (unsigned)mm, (unsigned)ss); g_oled.setFont(u8g2_font_fub17_tn); int16_t w = g_oled.getStrWidth(buf); g_oled.drawStr((OLED_WIDTH - w) / 2, 36, buf); g_oled.setFont(u8g2_font_4x6_tr); g_oled.drawStr((OLED_WIDTH - 36) / 2, 46, "UPTIME"); g_oled.setFont(u8g2_font_6x12_tr); snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.drawStr(0, 10, buf); snprintf(buf, sizeof(buf), "%.0fC %.0f%%", g_dhtTempC, g_dhtHumi); int16_t w2 = g_oled.getStrWidth(buf); g_oled.drawStr(OLED_WIDTH - w2 - 1, 10, buf); drawBrandingFooter(); g_oled.sendBuffer(); }
void oledDrawFace() { g_oled.clearBuffer(); bool blinking = ((g_animFrame % 60) < 3); int16_t lex = 32, rex = 96, ey = 22; uint8_t eyeW = 18, eyeH = 14; g_oled.drawEllipse(lex, ey, eyeW, eyeH); g_oled.drawEllipse(rex, ey, eyeW, eyeH); if (blinking) { g_oled.drawLine(lex - eyeW, ey, lex + eyeW, ey); g_oled.drawLine(rex - eyeW, ey, rex + eyeW, ey); } else { static int8_t gx = 0, gy = 0; if (g_animFrame % 30 == 0) { gx = random(-3, 4); gy = random(-2, 3); } g_oled.drawDisc(lex + gx, ey + gy, 3); g_oled.drawDisc(rex + gx, ey + gy, 3); } int16_t mx = OLED_WIDTH / 2; int16_t my = 48; uint8_t smileR = 12; if (g_nh3_final < 5.0f) { g_oled.drawArc(mx, my, smileR, 128, 0); } else if (g_nh3_final < 15.0f) { g_oled.drawLine(mx - smileR, my, mx + smileR, my); } else { g_oled.drawArc(mx, my, smileR, 0, 128); } char buf[20]; snprintf(buf, sizeof(buf), "NH3 %.2f", g_nh3_final); g_oled.setFont(u8g2_font_6x12_tr); g_oled.drawStr(0, 62, buf); g_oled.sendBuffer(); }

void oledDrawAutoCycle() {
  uint32_t now = millis();
  if (now - g_autoCycleLastSwap > AUTOCYCLE_INTERVAL_MS) { g_autoCycleLastSwap = now; g_autoCycleIdx++; if (g_autoCycleIdx > 9) g_autoCycleIdx = 1; }
  switch (g_autoCycleIdx) {
    case 1: oledDrawBall();          break; case 2: oledDrawScroll();        break;
    case 3: oledDrawHeart();         break; case 4: oledDrawWave();          break;
    case 5: oledDrawMatrixRain();    break; case 6: oledDrawSpectrum();      break;
    case 7: oledDrawParticleField(); break; case 8: oledDrawClock();         break;
    case 9: oledDrawFace();          break; default: oledDrawData();         break;
  }
}

void drawOled() {
  switch (g_oledMode) {
    case 0:  oledDrawData();          break; case 1:  oledDrawBall();          break;
    case 2:  oledDrawScroll();        break; case 3:  oledDrawHeart();         break;
    case 4:  oledDrawWave();          break; case 5:  oledDrawMatrixRain();    break;
    case 6:  oledDrawSpectrum();      break; case 7:  oledDrawParticleField(); break;
    case 8:  oledDrawClock();         break; case 9:  oledDrawFace();          break;
    case 10: oledDrawAutoCycle();     break; default: oledDrawData();          break;
  }
}

// =====================================================================
//  SECTION 10 : BUTTON, MILESTONES & SERIAL
// =====================================================================

void handleButton() {
  g_buttonState = digitalRead(PIN_BUTTON);
  uint32_t now = millis();
  if (g_buttonState == LOW && g_lastButtonState == HIGH) { g_buttonDownMs = now; g_longPressFired = false; }
  if (g_buttonState == LOW && !g_longPressFired && (now - g_buttonDownMs) >= BUTTON_LONG_MS) {
    g_longPressFired = true;
    if (g_measureActive) { g_measureActive = false; playBuzzerMode(1); } 
    else {
      g_measureActive = true; g_measureStartMs = millis(); g_measureDuration = DURATION_OPTIONS[g_durationIdx];
      g_beep25 = g_beep50 = g_beep75 = false; 
      g_baselineNh3 = g_nh3_final; g_baselineSet = true;
      playBuzzerMode(2);
    }
  }
  if (g_buttonState == HIGH && g_lastButtonState == LOW) {
    if (!g_longPressFired && (now - g_buttonDownMs) >= BUTTON_SHORT_MS) {
      g_durationIdx = (g_durationIdx + 1) % DURATION_OPTIONS_COUNT; playBuzzerMode(1);
    }
  }
  g_lastButtonState = g_buttonState;
}

void checkMilestoneBeeps() {
  if (!g_measureActive || g_measureDuration == 0) return;
  uint32_t elapsed = (millis() - g_measureStartMs) / 1000;
  uint32_t pct = (elapsed * 100) / g_measureDuration;
  if (!g_beep25 && pct >= 25) { g_beep25 = true; playBuzzerMode(1); }
  if (!g_beep50 && pct >= 50) { g_beep50 = true; playBuzzerMode(1); }
  if (!g_beep75 && pct >= 75) { g_beep75 = true; playBuzzerMode(1); }
  if (elapsed >= g_measureDuration) { g_measureActive = false; playBuzzerMode(15); }
}

void emitSerialState() {
  uint32_t now = millis();
  if (now - g_lastPrint < PRINT_INTERVAL_MS) return;
  g_lastPrint = now;
  Serial.printf("{\"type\":\"tick\",\"ts\":%lu,\"nh3_ppm\":%.2f,\"delta_adc\":%.0f,\"base_adc\":%.0f,\"adc\":%u}\n", 
    (unsigned long)now, g_nh3_final, g_delta_adc, g_base_adc, (unsigned)g_emaAdc);
}

// =====================================================================
//  SECTION 11 : SETUP & MAIN LOOP
// =====================================================================

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0); // Anti-Reboot
  Serial.begin(SERIAL_BAUD); delay(200);

  pinMode(PIN_STATUS_LED, OUTPUT); digitalWrite(PIN_STATUS_LED, LOW);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  analogReadResolution(12); analogSetAttenuation(ADC_11db); pinMode(PIN_MQ135, INPUT);

  g_oled.begin(); g_oled.clearBuffer(); g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(8, 12, "AEROMETER MGA"); g_oled.drawStr(20, 28, "v18 STD SENSE");
  g_oled.drawStr(16, 44, "ECOFLAR Research"); g_oled.drawStr(28, 60, "booting..."); g_oled.sendBuffer();

  g_dht.setup(PIN_DHT11, DHTesp::DHT11);

  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(PIN_BUZZER, BUZZER_BASE_FREQ, BUZZER_RESOLUTION);
  #else
    ledcSetup(BUZZER_LEDC_CHAN, BUZZER_BASE_FREQ, BUZZER_RESOLUTION); ledcAttachPin(PIN_BUZZER, BUZZER_LEDC_CHAN);
  #endif
  buzzerOff();

  delay(500); readDht11(); setupWiFi();
  if (MDNS.begin(MDNS_HOSTNAME)) { MDNS.addService("http", "tcp", 80); }
  setupHttpRoutes();

  g_calibrationMode = 1; g_calibrationStart = millis(); g_calibAdcSum = 0.0f; g_calibAdcCount = 0;
}

uint32_t g_lastDspTick = 0;

void loop() {
  uint32_t now = millis();
  g_server.handleClient();

  if (now - g_lastDhtRead >= DHT_READ_INTERVAL_MS) { g_lastDhtRead = now; readDht11(); }

  if (now - g_lastDspTick >= MQ135_LOOP_MS) {
    g_lastDspTick = now;
    sampleAndComputeNh3();
    g_prev_nh3 = g_nh3_final; g_havePrev = true;

    if (g_calibrationMode != 0) {
      if (millis() - g_calibrationStart >= MQ135_WARMUP_MS) {
          if (g_calibAdcCount > 0) {
              g_base_adc = g_calibAdcSum / (float)g_calibAdcCount; 
          }
          g_emaInit = false; 
          g_firstPpmInit = false;
          g_calibAdcSum = 0.0f;
          g_calibAdcCount = 0;
          g_calibrationMode = 0;
          g_warmupDone = true;
          
          Serial.println(F("[CALIB] AUTO ZERO BERHASIL:"));
          Serial.println(g_base_adc);
          playBuzzerMode(15);
      }
    } else {
      checkMilestoneBeeps();
    }
  }

  if (now - g_lastOledUpdate >= OLED_UPDATE_MS) {
    g_lastOledUpdate = now; g_animFrame++;
    if (g_calibrationMode != 0) {
      drawWarmupProgress(now - g_calibrationStart, MQ135_WARMUP_MS, "CALIBRATING ADC");
    } else {
      drawOled();
    }
  }

  refreshWifiStats(); handleButton(); emitSerialState();
  yield(); 
}