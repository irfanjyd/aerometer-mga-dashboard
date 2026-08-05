#include <Arduino.h> // FIX 1: Memaksa Arduino IDE memuat kamus tipe data (uint16_t) sejak baris pertama

/*****************************************************************************
 *  ========================================================================
 *  |  AEROMETER MGA — Multi Gas Analyzer (Enhanced Firmware)             |
 *  |  KIR SMAN 1 Plampang — ECOFLAR Research Project                    |
 *  |  Cat Litter Odor Absorption Study                                   |
 *  ========================================================================
 *
 *  Hardware Wiring (ESP32 DevKit V1 — 38 pin):
 *  --------------------------------------------------
 *    MQ-135  AO  -> GPIO 33   (ADC1_CH5)  [Analog gas sensor]
 *    DHT11   DATA-> GPIO 32   (with 10k pull-up to 3V3)
 *    Button  SIG -> GPIO 27   (active LOW, INPUT_PULLUP)
 *    Buzzer  SIG -> GPIO 25   (passive piezo, PWM via LEDC)
 *    OLED    SDA -> GPIO 21   (I2C)
 *            SCL -> GPIO 22   (I2C)
 *            VCC -> 3V3
 *            GND -> GND
 *
 *  Features:
 *    * MQ-135 with 100x oversampling + EMA filter (α = 0.15)
 *    * DHT11 temperature/humidity reading with sensor compensation
 *    * 4-gas calculation: NH3, CO2 (with +412 ppm offset), CO, Alcohol
 *    * Web API on port 80 — JSON output for dashboard compatibility
 *    * mDNS: http://aerometer.local/
 *    * 30-second MQ-135 warmup with progress bar on OLED
 *    * 10 OLED animation modes (0..9) + auto-cycle (10)
 *    * 16 buzzer sound modes (0..15) including sci-fi/drone/R2D2
 *    * Push button: short press = cycle duration, long press = start/stop
 *    * Measurement milestone beeps at 25% / 50% / 75% of duration
 *    * Auto "Connection Success" melody when WiFi first associates
 *    * Structured JSON-like serial debug output
 *
 *  HTTP API Endpoints:
 *    GET /data                 -> full JSON snapshot (see buildJson())
 *    GET /start?duration=N     -> start measurement (seconds)
 *    GET /stop                  -> stop active measurement
 *    GET /reset                 -> clear baseline (re-arm)
 *    GET /buzzer?mode=N         -> play buzzer sound N (0..15)
 *    GET /oled?mode=N           -> switch OLED animation to N (0..10)
 *
 *  /data JSON contract (must remain stable for dashboard):
 *    {
 *      "ts":      <millis>,
 *      "mq135":   { "adc","vout","rs","ratio","nh3","co2","co","alcohol" },
 *      "delta":   { "nh3","co2","co","alcohol","ratio" },
 *      "rel":     { "nh3","co2","co","alcohol" },
 *      "amp":     { "nh3","co2","co","alcohol" },
 *      "baseline":{ "set","nh3","co2","co","alcohol","ratio" },
 *      "dht11":   { "temp","humi","ok" },
 *      "wifi":    { "rssi","ip","connected" },
 *      "measure": { "active","elapsed","duration" },
 *      "buzzer":  { "mode" },
 *      "oled":    { "mode" }
 *    }
 *
 *  Author : ECOFLAR Research Team
 *  Target : ESP32 DevKit V1 (Arduino-ESP32 core 2.x / 3.x)
 *  License: MIT
 *****************************************************************************/

// =====================================================================
//  SECTION 1 : KONFIGURASI / CONFIGURATION  (ubah nilai di sini)
// =====================================================================

// ---- Pin Assignment / Penempatan Pin ----
#define PIN_MQ135         33      // ADC1_CH5 — MQ-135 analog output
#define PIN_DHT11         32      // DHT11 data line
#define PIN_BUTTON        27      // Push button (active LOW)
#define PIN_BUZZER        25      // Passive piezo buzzer (LEDC PWM)
#define PIN_OLED_SDA      21      // OLED I2C data
#define PIN_OLED_SCL      22      // OLED I2C clock

// ---- WiFi Credentials (jangan commit password production!) ----
#define WIFI_SSID         "iPhone"
#define WIFI_PASSWORD     "45454545"

// ---- mDNS Hostname ----
#define MDNS_HOSTNAME     "aerometer"

// ---- MQ-135 Electrical Constants (calibrated for this unit) ----
#define MQ135_RL_EFF      0.8246  // Effective load resistance (kΩ)
#define MQ135_R0          0.2668  // Sensor resistance in clean air (kΩ)
#define MQ135_VCC         3.3     // ESP32 ADC reference voltage
#define MQ135_ADC_MAX     4095.0  // 12-bit ADC full-scale
#define MQ135_WARMUP_MS   30000   // 30 seconds preheat
#define MQ135_OVERSAMPLE  100     // Samples averaged per reading
#define MQ135_EMA_ALPHA   0.15    // EMA smoothing factor (0..1, lower = smoother)

// ---- Gas Calculation Power-Law Coefficients (from MQ-135 datasheet) ----
//   ppm = a * pow(Rs/R0, b)
#define NH3_A             102.2
#define NH3_B             (-2.473)
#define CO2_A             110.47
#define CO2_B             (-2.862)
#define CO2_OFFSET        412     // Atmospheric CO2 baseline (ppm) — added after fit
#define CO_A              721.34
#define CO_B              (-3.837)
#define ALCOHOL_A         77.255
#define ALCOHOL_B         (-3.18)

// ---- DHT11 Settings ----
#define DHT_TYPE          DHT11
#define DHT_READ_INTERVAL_MS 2500

// ---- OLED SH1106 1.3" 128x64 ----
#define OLED_ADDR         0x3C
#define OLED_WIDTH        128
#define OLED_HEIGHT       64
#define OLED_UPDATE_MS    150   // refresh cadence for animation loop

// ---- Buzzer / LEDC PWM ----
#define BUZZER_LEDC_CHAN  0
#define BUZZER_RESOLUTION 8       // 8-bit resolution (0..255 duty)
#define BUZZER_BASE_FREQ 2000    // notional; we change frequency per-note

// ---- Measurement Defaults ----
#define DEFAULT_DURATION  3600    // default measurement length (seconds)
#define DURATION_OPTIONS_COUNT 5
// Cycle order for short button press
const uint16_t DURATION_OPTIONS[DURATION_OPTIONS_COUNT] = { 60, 300, 600, 1800, 3600 };

// ---- Animation / Buzzer mode limits ----
#define OLED_MODE_MIN     0
#define OLED_MODE_MAX     10      // 0..9 + 10=auto-cycle
#define BUZZER_MODE_MIN   0
#define BUZZER_MODE_MAX   15

// ---- Auto-cycle animation timing ----
#define AUTOCYCLE_INTERVAL_MS 5000  // 5 seconds per animation in mode 10

// ---- Serial Output ----
#define SERIAL_BAUD       115200
#define PRINT_INTERVAL_MS 1000     // structured debug line cadence

// ---- Button timing ----
#define BUTTON_SHORT_MS   50       // debounce
#define BUTTON_LONG_MS    1000     // long-press threshold

// ---- Misc ----
#define HTTP_PORT         80
#define LED_BUILTIN       2        // onboard LED for status feedback

// =====================================================================
//  SECTION 2 : INCLUDES
// =====================================================================
// (Arduino.h sudah dipindah ke paling atas)
#include <ArduinoJson.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <DHT.h>
#include <math.h>

// =====================================================================
//  SECTION 3 : GLOBAL OBJECTS & STATE
// =====================================================================

// ---- OLED (SH1106 128x64, software I2C via U8g2 — works on any pins) ----
// Using hardware I2C constructor so it picks up Wire (SDA=21, SCL=22).
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);

// ---- DHT11 sensor ----
DHT dht(PIN_DHT11, DHT_TYPE);

// ---- HTTP server ----
WebServer server(HTTP_PORT);

// ---- Application State ----
struct GasValues {
  float nh3;
  float co2;
  float co;
  float alcohol;
};

struct MqReading {
  uint16_t adc;
  float    vout;
  float    rs;
  float    ratio;
  GasValues gas;
};

struct DhtReading {
  float temp;
  float humi;
  bool  ok;
};

struct Baseline {
  bool       set;
  GasValues  gas;
  float      ratio;
};

struct Measurement {
  bool     active;
  uint32_t startMs;
  uint16_t duration;        // seconds
  // milestone flags
  bool     beep25;
  bool     beep50;
  bool     beep75;
};

struct WifiInfo {
  bool     connected;
  int8_t   rssi;
  IPAddress ip;
};

// ---- Globals ----
MqReading     g_mq;
DhtReading    g_dht;
Baseline      g_baseline;
Measurement   g_measure;
WifiInfo      g_wifi;

uint8_t       g_oledMode   = 0;
uint8_t       g_buzzerMode = 0;

uint32_t      g_lastOledUpdate   = 0;
uint32_t      g_lastDhtRead      = 0;
uint32_t      g_lastPrint        = 0;

// Previous reading (for delta computation)
MqReading     g_prevMq;
bool          g_havePrev = false;

// Auto-cycle state (mode 10)
uint8_t       g_autoIdx        = 1;     // start at animation 1
uint32_t      g_autoLastSwap   = 0;

// WiFi connection melody (one-shot)
bool          g_wifiMelodyPlayed = false;

// Animation state (persistent across frames so animations are smooth)
uint32_t      g_animFrame = 0;

// Warmup completion flag
bool          g_warmupDone = false;

// =====================================================================
//  SECTION 4 : FORWARD DECLARATIONS
// =====================================================================
void readMQ135();
void readDHT11();
void computeGases(MqReading &m);
void updateDelta();
void buildJson(String &out);
void handleData();
void handleStart();
void handleStop();
void handleReset();
void handleBuzzer();
void handleOled();
void handleRoot();
void setupWiFi();
void setupHttpRoutes();
void setupOled();
void playBuzzerMode(uint8_t mode);
void setBuzzerTone(uint32_t freq, uint8_t duty);
void buzzerOff();
void drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs);
void drawOled();
void oledDrawData();
void oledDrawBall();
void oledDrawScroll();
void oledDrawHeart();
void oledDrawWave();
void oledDrawMatrixRain();
void oledDrawSpectrum();
void oledDrawParticleField();
void oledDrawClock();
void oledDrawFace();
void oledDrawAutoCycle();
void drawBrandingFooter();
void handleButton();
void checkMilestoneBeeps();
void emitSerialState();
float emaFilter(float prev, float sample, float alpha);

// =====================================================================
//  SECTION 5 : BUZZER / SOUND PRIMITIVES (FIX 2: Core 3.x Safe)
//    Low-level PWM helper functions to drive the passive buzzer.
// =====================================================================

void buzzerOff() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(PIN_BUZZER, 0);
  ledcWrite(PIN_BUZZER, 0);
#else
  ledcWriteTone(BUZZER_LEDC_CHAN, 0);
#endif
}

// Set a continuous tone on the buzzer at given frequency/duty.
void setBuzzerTone(uint32_t freq, uint8_t duty) {
  if (freq == 0) {
    buzzerOff();
    return;
  }
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(PIN_BUZZER, freq);
  ledcWrite(PIN_BUZZER, duty);
#else
  // ledcWriteTone uses the channel we attach in setup()
  ledcWriteTone(BUZZER_LEDC_CHAN, freq);
  // Duty is set implicitly via ledcWriteTone to 50%; we can adjust afterwards
  ledcWrite(BUZZER_LEDC_CHAN, duty);
#endif
}

// Convenience: play a single note for a duration (blocking).
void playNote(uint32_t freq, uint32_t durationMs, uint8_t duty = 128) {
  setBuzzerTone(freq, duty);
  delay(durationMs);
  buzzerOff();
}

// Brief pause between notes — keeps melodies articulate.
void noteGap(uint32_t gapMs = 30) {
  buzzerOff();
  delay(gapMs);
}

// =====================================================================
//  SECTION 6 : BUZZER SOUND MODES (0..15)
//    Each mode is a self-contained function. Many block (use delay)
//    because they are short effects. The HTTP handler runs in a
//    separate task context so a brief block is acceptable.
// =====================================================================

// Mode 0 — Silence / Stop
void buzzer_mode0_silence() {
  buzzerOff();
}

// Mode 1 — Single short beep (acknowledgement)
void buzzer_mode1_beep() {
  playNote(2000, 80);
}

// Mode 2 — Double beep (success)
void buzzer_mode2_double() {
  playNote(2200, 80);
  noteGap(60);
  playNote(2600, 100);
}

// Mode 3 — Triple beep (warning)
void buzzer_mode3_triple() {
  for (int i = 0; i < 3; i++) {
    playNote(1800, 80);
    noteGap(70);
  }
}

// Mode 4 — Long alarm (continuous)
void buzzer_mode4_long() {
  playNote(1500, 1200);
}

// Mode 5 — Ascending scale (do-re-mi)
void buzzer_mode5_ascending() {
  uint32_t notes[] = { 523, 587, 659, 698, 784, 880, 988, 1047 };
  for (int i = 0; i < 8; i++) {
    playNote(notes[i], 90);
    noteGap(30);
  }
}

// Mode 6 — Descending scale
void buzzer_mode6_descending() {
  uint32_t notes[] = { 1047, 988, 880, 784, 698, 659, 587, 523 };
  for (int i = 0; i < 8; i++) {
    playNote(notes[i], 90);
    noteGap(30);
  }
}

// Mode 7 — Siren (oscillating high/low)
void buzzer_mode7_siren() {
  for (int cycle = 0; cycle < 4; cycle++) {
    for (int f = 600; f <= 1600; f += 50) {
      setBuzzerTone(f, 128);
      delay(8);
    }
    for (int f = 1600; f >= 600; f -= 50) {
      setBuzzerTone(f, 128);
      delay(8);
    }
  }
  buzzerOff();
}

// Mode 8 — Melody (simple tune: twinkle-like)
void buzzer_mode8_melody() {
  uint32_t notes[] = { 659, 659, 0, 659, 0, 523, 659, 0, 784, 0, 0, 0, 392, 0, 0, 0 };
  uint32_t durs[]  = { 200, 200, 100, 200, 100, 200, 200, 100, 400, 100, 100, 100, 400, 100, 100, 100 };
  for (int i = 0; i < 16; i++) {
    if (notes[i] == 0) {
      noteGap(durs[i]);
    } else {
      playNote(notes[i], durs[i]);
      noteGap(20);
    }
  }
}

// Mode 9 — Startup jingle (signature sound on boot)
void buzzer_mode9_startup() {
  // Quick rising arpeggio C-E-G-C
  uint32_t notes[] = { 523, 659, 784, 1047 };
  for (int i = 0; i < 4; i++) {
    playNote(notes[i], 120);
    noteGap(40);
  }
}

// Mode 10 — Error buzz (low & harsh)
void buzzer_mode10_error() {
  for (int i = 0; i < 3; i++) {
    playNote(180, 200);
    noteGap(80);
  }
}

// =====================================================================
//  NEW BUZZER MODES (11..15) — Sci-Fi / Drone / R2D2 / Connection
// =====================================================================

// Mode 11 — Drone Startup
//   Ascending frequency sweep 200Hz -> 1200Hz over 2 seconds.
void buzzer_mode11_droneStartup() {
  const uint32_t durationMs = 2000;
  const uint32_t startFreq = 200;
  const uint32_t endFreq   = 1200;
  const uint32_t steps     = 80;          // 25 ms per step
  const uint32_t stepMs    = durationMs / steps;
  for (uint32_t i = 0; i <= steps; i++) {
    float t = (float)i / (float)steps;
    // exponential curve gives a more "drone-like" perceived ramp
    float freq = startFreq * powf((float)endFreq / (float)startFreq, t);
    setBuzzerTone((uint32_t)freq, 128);
    delay(stepMs);
  }
  buzzerOff();
}

// Mode 12 — Drone Hover
//   200Hz carrier with slow amplitude modulation for ~3 seconds.
void buzzer_mode12_droneHover() {
  const uint32_t durationMs = 3000;
  const uint32_t freq       = 200;
  const uint32_t stepMs     = 20;
  const float    modRateHz  = 4.0f;      // amplitude wobble rate
  uint32_t t = 0;
  while (t < durationMs) {
    float phase = (t / 1000.0f) * modRateHz * 2.0f * PI;
    float amp   = 0.55f + 0.45f * sinf(phase);    // 0.1 .. 1.0
    uint8_t duty = (uint8_t)(amp * 255.0f);
    setBuzzerTone(freq, duty);
    delay(stepMs);
    t += stepMs;
  }
  buzzerOff();
}

// Mode 13 — Sci-Fi Laser
//   Quick descending sweep 2400Hz -> 200Hz over 500ms.
void buzzer_mode13_laser() {
  const uint32_t durationMs = 500;
  const uint32_t startFreq  = 2400;
  const uint32_t endFreq    = 200;
  const uint32_t steps      = 50;
  const uint32_t stepMs     = durationMs / steps;
  for (uint32_t i = 0; i <= steps; i++) {
    float t = (float)i / (float)steps;
    float freq = startFreq + (endFreq - startFreq) * t;
    setBuzzerTone((uint32_t)freq, 140);
    delay(stepMs);
  }
  buzzerOff();
}

// Mode 14 — R2-D2 Style
//   8 random beeps/boops in a droid-like tonal range.
void buzzer_mode14_r2d2() {
  // Seed from micros() so each invocation is unique
  randomSeed(micros() + analogRead(PIN_MQ135));
  const uint8_t n = 8;
  for (uint8_t i = 0; i < n; i++) {
    // Random frequency in a "chirpy" range 600..2600 Hz
    uint32_t freq = random(600, 2601);
    uint32_t dur  = random(40, 160);
    uint8_t  duty = random(90, 200);
    setBuzzerTone(freq, duty);
    delay(dur);
    // Brief silence between notes
    buzzerOff();
    delay(random(20, 90));
  }
  buzzerOff();
}

// Mode 15 — Connection Success
//   Pleasant 3-note ascending C-E-G major chord arpeggio.
//   This is also auto-played once when WiFi first associates.
void buzzer_mode15_connection() {
  const uint32_t notes[] = { 523, 659, 784 };   // C5 E5 G5
  const uint32_t durs[]  = { 140, 140, 260 };
  for (uint8_t i = 0; i < 3; i++) {
    playNote(notes[i], durs[i]);
    noteGap(30);
  }
}

// Dispatcher — call the right mode function.
void playBuzzerMode(uint8_t mode) {
  g_buzzerMode = mode;
  switch (mode) {
    case 0:  buzzer_mode0_silence();      break;
    case 1:  buzzer_mode1_beep();         break;
    case 2:  buzzer_mode2_double();       break;
    case 3:  buzzer_mode3_triple();      break;
    case 4:  buzzer_mode4_long();         break;
    case 5:  buzzer_mode5_ascending();    break;
    case 6:  buzzer_mode6_descending();  break;
    case 7:  buzzer_mode7_siren();        break;
    case 8:  buzzer_mode8_melody();       break;
    case 9:  buzzer_mode9_startup();     break;
    case 10: buzzer_mode10_error();       break;
    case 11: buzzer_mode11_droneStartup();break;
    case 12: buzzer_mode12_droneHover();  break;
    case 13: buzzer_mode13_laser();       break;
    case 14: buzzer_mode14_r2d2();        break;
    case 15: buzzer_mode15_connection();  break;
    default: buzzerOff();                 break;
  }
}

// =====================================================================
//  SECTION 7 : MQ-135 GAS SENSOR
//    Reads ADC with oversampling + EMA filter, then computes Rs/R0/ratio
//    and the 4 gas ppm values using power-law curves.
// =====================================================================

float emaFilter(float prev, float sample, float alpha) {
  if (!isfinite(prev)) return sample;
  return alpha * sample + (1.0f - alpha) * prev;
}

// Take N raw ADC samples and return their average (oversampling denoise).
uint16_t readAdcOversampled(uint8_t pin, uint8_t n) {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < n; i++) {
    sum += analogRead(pin);
    delayMicroseconds(200);    // small spacing for stable readings
  }
  return (uint16_t)(sum / n);
}

void readMQ135() {
  static float  emaAdc  = 0.0f;
  static bool   emaInit = false;

  // 1) Raw oversampled ADC
  uint16_t rawAdc = readAdcOversampled(PIN_MQ135, MQ135_OVERSAMPLE);

  // 2) EMA low-pass filter on the ADC reading (denoise)
  if (!emaInit) {
    emaAdc  = (float)rawAdc;
    emaInit = true;
  } else {
    emaAdc = emaFilter(emaAdc, (float)rawAdc, MQ135_EMA_ALPHA);
  }
  uint16_t adc = (uint16_t)constrain((int)emaAdc, 0, (int)MQ135_ADC_MAX);

  // 3) Convert ADC to voltage
  float vout = ((float)adc / MQ135_ADC_MAX) * MQ135_VCC;

  // 4) Compute sensor resistance Rs (voltage divider with RL)
  //    Rs = RL * (VCC - Vout) / Vout
  float rs = 0.0f;
  if (vout > 0.001f) {
    rs = MQ135_RL_EFF * (MQ135_VCC - vout) / vout;
  } else {
    rs = 9999.0f;     // open-circuit fallback
  }

  // 5) Ratio Rs/R0
  float ratio = rs / MQ135_R0;

  // Store raw electrical values
  g_mq.adc   = adc;
  g_mq.vout  = vout;
  g_mq.rs    = rs;
  g_mq.ratio = ratio;

  // 6) Compute gas ppm values
  computeGases(g_mq);

  // 7) Establish baseline automatically on first valid reading (if not set)
  if (!g_baseline.set && g_warmupDone) {
    g_baseline.gas    = g_mq.gas;
    g_baseline.ratio  = ratio;
    g_baseline.set    = true;
    Serial.println(F("{\"event\":\"baseline_set\",\"nh3\":1}"));
  }
}

void computeGases(MqReading &m) {
  // Power-law: ppm = a * (Rs/R0)^b
  // Guard against negative/zero ratio (mathematically impossible but
  // safer for floating-point edge cases).
  float r = (m.ratio > 0.0001f) ? m.ratio : 0.0001f;

  m.gas.nh3     = NH3_A     * powf(r, NH3_B);
  m.gas.co2     = CO2_A     * powf(r, CO2_B) + CO2_OFFSET;
  m.gas.co      = CO_A      * powf(r, CO_B);
  m.gas.alcohol = ALCOHOL_A * powf(r, ALCOHOL_B);

  // Sanity clamp (no negatives)
  if (m.gas.nh3     < 0) m.gas.nh3     = 0;
  if (m.gas.co2     < 0) m.gas.co2     = 0;
  if (m.gas.co      < 0) m.gas.co      = 0;
  if (m.gas.alcohol < 0) m.gas.alcohol = 0;
}

// Compute deltas (current - previous) and store previous.
void updateDelta() {
  if (g_havePrev) {
    // deltas are stored in g_mq as derived fields via the /data builder
    // (We compute them on the fly in buildJson.)
  }
  g_prevMq   = g_mq;
  g_havePrev = true;
}

// =====================================================================
//  SECTION 8 : DHT11 TEMPERATURE/HUMIDITY
// =====================================================================

void readDHT11() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    g_dht.ok = false;
    // Keep last good values so the dashboard doesn't blank out
    return;
  }
  g_dht.temp = t;
  g_dht.humi = h;
  g_dht.ok   = true;
}

// Apply simple temperature compensation to gas readings (illustrative).
// The MQ-135 datasheet suggests a small correction factor for temperature;
// we apply a soft linear correction here.
void applyTempCompensation() {
  if (!g_dht.ok) return;
  // Reference: 20°C, 65% RH (typical MQ-135 calibration point)
  // Correction factor a = 1 + k*(T - 20) where k ~ 0.015
  float factor = 1.0f + 0.015f * (g_dht.temp - 20.0f);
  g_mq.gas.nh3     *= factor;
  g_mq.gas.co      *= factor;
  g_mq.gas.alcohol *= factor;
  // CO2 less affected but apply mild factor
  g_mq.gas.co2     *= (1.0f + 0.005f * (g_dht.temp - 20.0f));
}

// =====================================================================
//  SECTION 9 : HTTP SERVER & JSON BUILDER
// =====================================================================

// FIX 3: Memindahkan Helper ke atas buildJson agar tidak terjadi scope error
// Small numeric helpers (avoid pulling in heavier dependencies).
float round2(float v) { return roundf(v * 100.0f) / 100.0f; }
float round3(float v) { return roundf(v * 1000.0f) / 1000.0f; }
float round4(float v) { return roundf(v * 10000.0f) / 10000.0f; }

float safeDiv(float a, float b) {
  if (fabsf(b) < 0.0001f) return 1.0f;
  return a / b;
}

float safePct(float delta, float base) {
  if (fabsf(base) < 0.0001f) return 0.0f;
  return (delta / base) * 100.0f;
}

// Build the /data JSON response. Must match dashboard contract exactly.
void buildJson(String &out) {
  // We use ArduinoJson to keep the structure clean and avoid manual
  // escaping mistakes. Estimated ~700 bytes; we allocate 1024 to be safe.
  StaticJsonDocument<1024> doc;

  // ts — system uptime in milliseconds
  doc["ts"] = (uint32_t)millis();

  // mq135 block
  JsonObject mq = doc.createNestedObject("mq135");
  mq["adc"]     = g_mq.adc;
  mq["vout"]    = round2(g_mq.vout);
  mq["rs"]      = round2(g_mq.rs);
  mq["ratio"]   = round4(g_mq.ratio);
  mq["nh3"]     = round2(g_mq.gas.nh3);
  mq["co2"]     = round2(g_mq.gas.co2);
  mq["co"]      = round2(g_mq.gas.co);
  mq["alcohol"] = round2(g_mq.gas.alcohol);

  // delta block (current - previous). If no previous, zeros.
  JsonObject d = doc.createNestedObject("delta");
  d["nh3"]     = round3(g_mq.gas.nh3     - g_prevMq.gas.nh3);
  d["co2"]     = round3(g_mq.gas.co2     - g_prevMq.gas.co2);
  d["co"]      = round3(g_mq.gas.co      - g_prevMq.gas.co);
  d["alcohol"] = round3(g_mq.gas.alcohol - g_prevMq.gas.alcohol);
  d["ratio"]   = round4(g_mq.ratio       - g_prevMq.ratio);

  // rel block (current / baseline) — relative change since baseline set
  JsonObject rel = doc.createNestedObject("rel");
  if (g_baseline.set) {
    rel["nh3"]     = safeDiv(g_mq.gas.nh3,     g_baseline.gas.nh3);
    rel["co2"]     = safeDiv(g_mq.gas.co2,     g_baseline.gas.co2);
    rel["co"]      = safeDiv(g_mq.gas.co,      g_baseline.gas.co);
    rel["alcohol"] = safeDiv(g_mq.gas.alcohol, g_baseline.gas.alcohol);
  } else {
    rel["nh3"] = 1.0; rel["co2"] = 1.0; rel["co"] = 1.0; rel["alcohol"] = 1.0;
  }

  // amp block (amplitude percentage vs baseline) — |delta| / baseline * 100
  JsonObject amp = doc.createNestedObject("amp");
  if (g_baseline.set) {
    amp["nh3"]     = safePct(g_mq.gas.nh3     - g_baseline.gas.nh3,     g_baseline.gas.nh3);
    amp["co2"]     = safePct(g_mq.gas.co2     - g_baseline.gas.co2,   g_baseline.gas.co2);
    amp["co"]      = safePct(g_mq.gas.co      - g_baseline.gas.co,     g_baseline.gas.co);
    amp["alcohol"] = safePct(g_mq.gas.alcohol - g_baseline.gas.alcohol, g_baseline.gas.alcohol);
  } else {
    amp["nh3"] = 0.0; amp["co2"] = 0.0; amp["co"] = 0.0; amp["alcohol"] = 0.0;
  }

  // baseline block
  JsonObject b = doc.createNestedObject("baseline");
  b["set"]     = g_baseline.set ? 1 : 0;
  b["nh3"]     = round2(g_baseline.gas.nh3);
  b["co2"]     = round2(g_baseline.gas.co2);
  b["co"]      = round2(g_baseline.gas.co);
  b["alcohol"] = round2(g_baseline.gas.alcohol);
  b["ratio"]   = round4(g_baseline.ratio);

  // dht11 block
  JsonObject dh = doc.createNestedObject("dht11");
  dh["temp"] = round2(g_dht.temp);
  dh["humi"] = round2(g_dht.humi);
  dh["ok"]   = g_dht.ok ? 1 : 0;

  // wifi block
  JsonObject w = doc.createNestedObject("wifi");
  w["rssi"]      = g_wifi.rssi;
  w["ip"]        = g_wifi.ip.toString();
  w["connected"] = g_wifi.connected ? 1 : 0;

  // measure block
  uint32_t elapsed = g_measure.active ? (millis() - g_measure.startMs) / 1000 : 0;
  JsonObject me = doc.createNestedObject("measure");
  me["active"]  = g_measure.active ? 1 : 0;
  me["elapsed"] = elapsed;
  me["duration"] = g_measure.duration;

  // buzzer & oled mode
  JsonObject bz = doc.createNestedObject("buzzer");
  bz["mode"] = g_buzzerMode;
  JsonObject ol = doc.createNestedObject("oled");
  ol["mode"] = g_oledMode;

  serializeJson(doc, out);
}

// ---- HTTP Handlers ----

void handleRoot() {
  // Tiny landing page with clickable links to endpoints.
  String html = F(
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<title>Aerometer MGA</title>"
    "<style>body{font-family:monospace;background:#0b0e14;color:#9be7ff;"
    "padding:20px}a{color:#00e676}h1{color:#fff}</style></head><body>"
    "<h1>AEROMETER MGA</h1>"
    "<p>KIR SMAN 1 Plampang — ECOFLAR Research</p>"
    "<ul>"
    "<li><a href='/data'>/data</a> — JSON sensor snapshot</li>"
    "<li><a href='/start?duration=60'>/start?duration=60</a></li>"
    "<li><a href='/stop'>/stop</a></li>"
    "<li><a href='/reset'>/reset</a></li>"
    "<li><a href='/buzzer?mode=15'>/buzzer?mode=15</a> (0..15)</li>"
    "<li><a href='/oled?mode=5'>/oled?mode=5</a>   (0..10)</li>"
    "</ul></body></html>"
  );
  server.send(200, "text/html", html);
}

void handleData() {
  String json;
  buildJson(json);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", json);
}

void handleStart() {
  uint16_t dur = DEFAULT_DURATION;
  if (server.hasArg("duration")) {
    long v = server.arg("duration").toInt();
    if (v > 0 && v <= 86400) dur = (uint16_t)v;
  }
  g_measure.active  = true;
  g_measure.startMs = millis();
  g_measure.duration = dur;
  g_measure.beep25 = false;
  g_measure.beep50 = false;
  g_measure.beep75 = false;
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json",
              String("{\"ok\":true,\"cmd\":\"start\",\"duration\":") + dur + "}");
  Serial.printf("{\"event\":\"measure_start\",\"duration\":%u}\n", dur);
}

void handleStop() {
  g_measure.active = false;
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", "{\"ok\":true,\"cmd\":\"stop\"}");
  Serial.println(F("{\"event\":\"measure_stop\"}"));
}

void handleReset() {
  g_measure.active = false;
  g_baseline.set   = false;
  g_havePrev       = false;
  g_measure.beep25 = g_measure.beep50 = g_measure.beep75 = false;
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", "{\"ok\":true,\"cmd\":\"reset\"}");
  Serial.println(F("{\"event\":\"baseline_reset\"}"));
}

void handleBuzzer() {
  uint8_t mode = 0;
  if (server.hasArg("mode")) {
    long v = server.arg("mode").toInt();
    if (v >= BUZZER_MODE_MIN && v <= BUZZER_MODE_MAX) mode = (uint8_t)v;
  }
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json",
              String("{\"ok\":true,\"cmd\":\"buzzer\",\"mode\":") + mode + "}");
  // Play in the handler (it runs in the WiFi task; brief block is OK).
  playBuzzerMode(mode);
  Serial.printf("{\"event\":\"buzzer\",\"mode\":%u}\n", mode);
}

void handleOled() {
  uint8_t mode = 0;
  if (server.hasArg("mode")) {
    long v = server.arg("mode").toInt();
    if (v >= OLED_MODE_MIN && v <= OLED_MODE_MAX) mode = (uint8_t)v;
  }
  g_oledMode = mode;
  g_autoIdx = 1;            // restart auto-cycle from animation 1
  g_autoLastSwap = millis();
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json",
              String("{\"ok\":true,\"cmd\":\"oled\",\"mode\":") + mode + "}");
  Serial.printf("{\"event\":\"oled\",\"mode\":%u}\n", mode);
}

void setupHttpRoutes() {
  server.on("/",         HTTP_GET, handleRoot);
  server.on("/data",     HTTP_GET, handleData);
  server.on("/start",    HTTP_GET, handleStart);
  server.on("/stop",     HTTP_GET, handleStop);
  server.on("/reset",    HTTP_GET, handleReset);
  server.on("/buzzer",   HTTP_GET, handleBuzzer);
  server.on("/oled",     HTTP_GET, handleOled);
  server.onNotFound([]() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(404, "application/json", "{\"ok\":false,\"err\":\"not_found\"}");
  });
  server.begin();
  Serial.println(F("{\"event\":\"http_started\",\"port\":80}"));
}

// =====================================================================
//  SECTION 10 : WIFI / MDNS
// =====================================================================

void setupWiFi() {
  Serial.printf("{\"event\":\"wifi_connect\",\"ssid\":\"%s\"}\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t startAttempt = millis();
  // Try for up to 30 seconds to associate
  while (WiFi.status() != WL_CONNECTED &&
         (millis() - startAttempt) < 30000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    g_wifi.connected = true;
    g_wifi.rssi = WiFi.RSSI();
    g_wifi.ip   = WiFi.localIP();

    Serial.printf("{\"event\":\"wifi_connected\",\"ip\":\"%s\",\"rssi\":%d}\n",
                  g_wifi.ip.toString().c_str(), g_wifi.rssi);

    // mDNS responder so dashboard can hit http://aerometer.local
    if (MDNS.begin(MDNS_HOSTNAME)) {
      MDNS.addService("http", "tcp", HTTP_PORT);
      Serial.printf("{\"event\":\"mdns_ready\",\"host\":\"%s.local\"}\n",
                    MDNS_HOSTNAME);
    } else {
      Serial.println(F("{\"event\":\"mdns_failed\"}"));
    }
  } else {
    g_wifi.connected = false;
    Serial.println(F("{\"event\":\"wifi_failed\",\"fallback\":\"ap\"}"));
    // Fallback: start a soft AP so the device is still reachable.
    WiFi.softAP("Aerometer-MGA", "aerometer123");
    g_wifi.ip = WiFi.softAPIP();
    Serial.printf("{\"event\":\"ap_started\",\"ip\":\"%s\"}\n",
                  g_wifi.ip.toString().c_str());
  }
}

// Periodically refresh WiFi stats so /data shows current RSSI.
void refreshWifiStats() {
  static uint32_t lastRefresh = 0;
  if (millis() - lastRefresh < 5000) return;
  lastRefresh = millis();

  if (WiFi.status() == WL_CONNECTED) {
    g_wifi.connected = true;
    g_wifi.rssi      = WiFi.RSSI();
    g_wifi.ip        = WiFi.localIP();

    // One-shot "Connection Success" melody when first connected.
    if (!g_wifiMelodyPlayed) {
      g_wifiMelodyPlayed = true;
      playBuzzerMode(15);
      Serial.println(F("{\"event\":\"connection_melody\",\"mode\":15}"));
    }
  } else {
    g_wifi.connected = false;
    // Keep retrying in the background
    static uint32_t lastRetry = 0;
    if (millis() - lastRetry > 10000) {
      lastRetry = millis();
      WiFi.reconnect();
    }
  }
}

// =====================================================================
//  SECTION 11 : OLED DISPLAY & ANIMATIONS (modes 0..9 + auto 10)
// =====================================================================

void setupOled() {
  u8g2.begin();
  u8g2.setFontMode(1);            // transparent mode for layering
  u8g2.setDrawColor(1);
  u8g2.clearDisplay();
}

// Show 30-second warmup progress bar before readings are trusted.
void drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr(8, 14, "AEROMETER MGA");
  u8g2.drawStr(8, 28, "MQ-135 Warmup...");

  // Progress bar
  uint8_t barX = 8, barY = 40, barW = 112, barH = 12;
  u8g2.drawFrame(barX, barY, barW, barH);
  float pct = (float)elapsedMs / (float)totalMs;
  if (pct > 1.0f) pct = 1.0f;
  uint8_t fill = (uint8_t)(pct * (barW - 2));
  u8g2.drawBox(barX + 1, barY + 1, fill, barH - 2);

  // Percent text
  char buf[16];
  snprintf(buf, sizeof(buf), "%d%%", (int)(pct * 100));
  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr(48, 60, buf);

  u8g2.sendBuffer();
}

// Small persistent "AEROMETER MGA" footer used across animations.
void drawBrandingFooter() {
  u8g2.setFont(u8g2_font_4x6_tr);
  u8g2.drawStr(0, OLED_HEIGHT - 1, "AEROMETER MGA");
}

// ----- Mode 0 : Data Display (default dashboard) -----
void oledDrawData() {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr(0, 9, "AEROMETER MGA");
  u8g2.drawLine(0, 11, 128, 11);

  char buf[24];
  snprintf(buf, sizeof(buf), "NH3:%6.1f", g_mq.gas.nh3);    u8g2.drawStr(0, 22, buf);
  snprintf(buf, sizeof(buf), "CO2:%6.1f", g_mq.gas.co2);    u8g2.drawStr(0, 33, buf);
  snprintf(buf, sizeof(buf), "CO :%6.1f", g_mq.gas.co);      u8g2.drawStr(0, 44, buf);
  snprintf(buf, sizeof(buf), "Alc:%6.1f", g_mq.gas.alcohol); u8g2.drawStr(0, 55, buf);

  // Right column: DHT + RSSI
  snprintf(buf, sizeof(buf), "T:%4.1fC", g_dht.temp); u8g2.drawStr(72, 22, buf);
  snprintf(buf, sizeof(buf), "H:%4.1f%%", g_dht.humi); u8g2.drawStr(72, 33, buf);
  snprintf(buf, sizeof(buf), "R:%4ddB", g_wifi.rssi);  u8g2.drawStr(72, 44, buf);

  // Measurement indicator
  if (g_measure.active) {
    u8g2.drawStr(72, 55, "*REC");
  } else {
    u8g2.drawStr(72, 55, "idle");
  }

  u8g2.sendBuffer();
}

// ----- Mode 1 : Bouncing Ball -----
void oledDrawBall() {
  static int8_t x = 10, y = 20;
  static int8_t dx = 2, dy = 1;
  u8g2.clearBuffer();
  u8g2.drawDisc(x, y, 4);
  x += dx; y += dy;
  if (x <= 4 || x >= OLED_WIDTH - 5)  dx = -dx;
  if (y <= 4 || y >= OLED_HEIGHT - 5) dy = -dy;
  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 2 : Scrolling Text -----
void oledDrawScroll() {
  static int16_t offset = OLED_WIDTH;
  const char *msg = "AEROMETER MGA  --  ECOFLAR  --  KIR SMAN 1 PLAMPANG  --  ";
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr(offset, 32, msg);
  offset -= 2;
  int16_t msgW = u8g2.getStrWidth(msg);
  if (offset < -msgW) offset = OLED_WIDTH;
  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 3 : Beating Heart -----
void oledDrawHeart() {
  // Pulse size follows a heartbeat envelope
  uint32_t t = millis();
  float phase = (t % 1200) / 1200.0f;
  float pulse = 0.5f + 0.5f * sinf(phase * 2.0f * PI);
  int r = 8 + (int)(6 * pulse);
  int cx = OLED_WIDTH / 2;
  int cy = OLED_HEIGHT / 2 - 4;

  u8g2.clearBuffer();
  // Draw heart using two circles + triangle
  u8g2.drawDisc(cx - r/2, cy - r/3, r/2);
  u8g2.drawDisc(cx + r/2, cy - r/3, r/2);
  u8g2.drawTriangle(cx - r, cy, cx + r, cy, cx, cy + r + 2);
  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 4 : Sine Wave -----
void oledDrawWave() {
  uint32_t t = millis();
  u8g2.clearBuffer();
  for (int x = 0; x < OLED_WIDTH; x++) {
    float p = (x + t / 12.0f) * 0.15f;
    int y = (OLED_HEIGHT / 2) + (int)(18 * sinf(p));
    u8g2.drawPixel(x, y);
  }
  drawBrandingFooter();
  u8g2.sendBuffer();
}

// =====================================================================
//  NEW ANIMATIONS (5..9)
// =====================================================================

// ----- Mode 5 : Matrix Rain -----
//   Classic falling green characters (we draw white on OLED).
//   Each column has a stream of chars whose head moves downward.
void oledDrawMatrixRain() {
  static uint8_t  headY[OLED_WIDTH];       // current head position per column
  static uint8_t  speed[OLED_WIDTH];       // per-column fall speed
  static bool     init = false;
  if (!init) {
    for (int x = 0; x < OLED_WIDTH; x++) {
      headY[x] = (uint8_t)random(0, OLED_HEIGHT);
      speed[x] = (uint8_t)random(1, 4);
    }
    init = true;
  }

  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_4x6_tr);

  for (int x = 0; x < OLED_WIDTH; x += 5) {     // step by char width (4 px + 1 gap)
    // Draw the trail (a few chars above the head)
    for (int k = 0; k < 6; k++) {
      int yy = (int)headY[x] - k * 6;
      if (yy < 0) yy += OLED_HEIGHT;
      // Dimmer tail chars (we draw fewer pixels by using a "sparse" char)
      char ch = (char)random(33, 90);       // ASCII printable
      
      // FIX 4: Mencegah Memori Bocor (Memory Leak) akibat String fragmenting
      char str[2] = {ch, '\0'};             
      
      if (k == 0) {
        // Brighter head — draw twice for emphasis
        u8g2.drawStr(x, yy, str);
      } else if (k < 4) {
        u8g2.drawStr(x, yy, str);
      }
    }
    // Advance the head for next frame
    headY[x] += speed[x];
    if (headY[x] >= OLED_HEIGHT) {
      headY[x] = 0;
      // occasional reset of speed for variety
      if (random(0, 10) == 0) {
        speed[x] = (uint8_t)random(1, 4);
      }
    }
  }

  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 6 : Spectrum Analyzer -----
//   Four animated bars whose heights track the current gas values.
void oledDrawSpectrum() {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_4x6_tr);

  // Pick sane display ranges per gas (auto-scaled to typical values).
  // Bar height: 0..48 px (leaves 16 for header/footer).
  const int maxH = 48;
  const int baseY = OLED_HEIGHT - 6;

  // Normalize each gas into 0..1 based on a soft cap.
  float n_nh3     = constrain(g_mq.gas.nh3     / 50.0f,  0.0f, 1.0f);
  float n_co2     = constrain((g_mq.gas.co2 - CO2_OFFSET) / 1500.0f, 0.0f, 1.0f);
  float n_co      = constrain(g_mq.gas.co      / 35.0f,  0.0f, 1.0f);
  float n_alcohol = constrain(g_mq.gas.alcohol / 10.0f,  0.0f, 1.0f);

  // 4 bars, each 24px wide with 8px gaps (4*24 + 3*8 + 2*8 = 120; pad 4 each side)
  const int barW = 22;
  const int gap  = 8;
  const int startX = 6;
  const char* labels[] = { "NH3", "CO2", "CO", "ALC" };
  float vals[] = { n_nh3, n_co2, n_co, n_alcohol };

  for (int i = 0; i < 4; i++) {
    int x = startX + i * (barW + gap);
    int h = (int)(vals[i] * maxH);
    // Frame
    u8g2.drawFrame(x, baseY - maxH, barW, maxH);
    // Fill (bottom-up)
    u8g2.drawBox(x + 1, baseY - h, barW - 2, h);
    // Label below
    u8g2.drawStr(x + 2, OLED_HEIGHT - 1, labels[i]);
  }

  // Top-right header
  u8g2.drawStr(0, 6, "SPECTRUM");
  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 7 : Particle Field -----
//   Particles drift around; count scales with overall gas concentration.
void oledDrawParticleField() {
  #define MAX_PARTICLES 36
  static int8_t  px[MAX_PARTICLES];
  static int8_t  py[MAX_PARTICLES];
  static int8_t  pvx[MAX_PARTICLES];
  static int8_t  pvy[MAX_PARTICLES];
  static bool    pInit = false;
  if (!pInit) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
      px[i]  = random(0, OLED_WIDTH);
      py[i]  = random(0, OLED_HEIGHT);
      pvx[i] = random(-1, 2);
      pvy[i] = random(-1, 2);
    }
    pInit = true;
  }

  // Particle count proportional to (clamped) total gas "load".
  float totalGas = constrain(
    (g_mq.gas.nh3 / 50.0f) +
    ((g_mq.gas.co2 - CO2_OFFSET) / 1500.0f) +
    (g_mq.gas.co / 35.0f) +
    (g_mq.gas.alcohol / 10.0f),
    0.0f, 4.0f
  );
  int activeCount = 6 + (int)((totalGas / 4.0f) * (MAX_PARTICLES - 6));

  u8g2.clearBuffer();
  for (int i = 0; i < activeCount; i++) {
    // Update position
    px[i] += pvx[i];
    py[i] += pvy[i];
    // Bounce off edges
    if (px[i] <= 0 || px[i] >= OLED_WIDTH - 1)  pvx[i] = -pvx[i];
    if (py[i] <= 0 || py[i] >= OLED_HEIGHT - 1) pvy[i] = -pvy[i];
    // Draw small 2x2 dot
    u8g2.drawBox(px[i], py[i], 2, 2);
  }
  drawBrandingFooter();
  u8g2.sendBuffer();
  #undef MAX_PARTICLES
}

// ----- Mode 8 : Digital Clock -----
//   Large uptime display in MM:SS plus gas mini-readout in the corner.
void oledDrawClock() {
  u8g2.clearBuffer();
  uint32_t secs = millis() / 1000;
  uint32_t mm = (secs / 60) % 60;
  uint32_t hh = (secs / 3600);
  uint32_t ss = secs % 60;

  // Big font for time (we approximate "big" with u8g2 font 10x20)
  u8g2.setFont(u8g2_font_10x20_tr);
  char buf[16];
  snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
           (unsigned long)hh, (unsigned long)mm, (unsigned long)ss);
  // Center the time string
  int w = u8g2.getStrWidth(buf);
  u8g2.drawStr((OLED_WIDTH - w) / 2, 28, buf);

  // Gas mini-readout bottom-left
  u8g2.setFont(u8g2_font_4x6_tr);
  snprintf(buf, sizeof(buf), "NH3:%.1f CO2:%.0f", g_mq.gas.nh3, g_mq.gas.co2);
  u8g2.drawStr(0, 44, buf);
  snprintf(buf, sizeof(buf), "CO:%.1f ALC:%.1f", g_mq.gas.co, g_mq.gas.alcohol);
  u8g2.drawStr(0, 52, buf);

  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 9 : Face / Eyes -----
//   Two eyes that blink every few seconds and "look around".
void oledDrawFace() {
  static uint32_t lastBlink = 0;
  static bool     blinking  = false;
  static uint32_t blinkStart = 0;
  static int8_t   lookX = 0, lookY = 0;
  static uint32_t lastLook = 0;

  uint32_t now = millis();

  // Random gaze change every ~700 ms
  if (now - lastLook > 700) {
    lookX = (int8_t)random(-3, 4);
    lookY = (int8_t)random(-2, 3);
    lastLook = now;
  }

  // Blink every ~3 seconds
  if (!blinking && (now - lastBlink > 3000)) {
    blinking = true;
    blinkStart = now;
  }
  if (blinking && (now - blinkStart > 150)) {
    blinking = false;
    lastBlink = now;
  }

  u8g2.clearBuffer();

  // Two eyes
  const int eyeW = 28, eyeH = 20;
  const int eyeY = 16;
  const int leftX = 16, rightX = OLED_WIDTH - 16 - eyeW;

  // Eye outline (round frame)
  u8g2.drawRFrame(leftX,  eyeY, eyeW, eyeH, 6);
  u8g2.drawRFrame(rightX, eyeY, eyeW, eyeH, 6);

  if (blinking) {
    // Closed eyes = horizontal line through middle
    u8g2.drawLine(leftX, eyeY + eyeH/2, leftX + eyeW, eyeY + eyeH/2);
    u8g2.drawLine(rightX, eyeY + eyeH/2, rightX + eyeW, eyeY + eyeH/2);
  } else {
    // Pupils (small filled circles) positioned by gaze
    int px = eyeW / 2 + lookX;
    int py = eyeH / 2 + lookY;
    u8g2.drawDisc(leftX  + px, eyeY + py, 4);
    u8g2.drawDisc(rightX + px, eyeY + py, 4);
  }

  // Mouth — small smile arc
  u8g2.drawArc(OLED_WIDTH / 2, 52, 12, 0, 180);

  drawBrandingFooter();
  u8g2.sendBuffer();
}

// ----- Mode 10 : Auto-Cycle -----
//   Cycles through animation modes 1..9 every 5 seconds for entertainment.
void oledDrawAutoCycle() {
  uint32_t now = millis();
  if (now - g_autoLastSwap > AUTOCYCLE_INTERVAL_MS) {
    g_autoLastSwap = now;
    g_autoIdx++;
    if (g_autoIdx > 9) g_autoIdx = 1;   // wrap (1..9)
  }
  // Dispatch to current animation
  switch (g_autoIdx) {
    case 1: oledDrawBall();         break;
    case 2: oledDrawScroll();       break;
    case 3: oledDrawHeart();        break;
    case 4: oledDrawWave();         break;
    case 5: oledDrawMatrixRain();   break;
    case 6: oledDrawSpectrum();     break;
    case 7: oledDrawParticleField();break;
    case 8: oledDrawClock();        break;
    case 9: oledDrawFace();         break;
    default: oledDrawBall();        break;
  }
}

// Top-level OLED dispatcher.
void drawOled() {
  switch (g_oledMode) {
    case 0:  oledDrawData();          break;
    case 1:  oledDrawBall();          break;
    case 2:  oledDrawScroll();        break;
    case 3:  oledDrawHeart();         break;
    case 4:  oledDrawWave();          break;
    case 5:  oledDrawMatrixRain();    break;
    case 6:  oledDrawSpectrum();      break;
    case 7:  oledDrawParticleField(); break;
    case 8:  oledDrawClock();         break;
    case 9:  oledDrawFace();          break;
    case 10: oledDrawAutoCycle();     break;
    default: oledDrawData();          break;
  }
}

// =====================================================================
//  SECTION 12 : BUTTON HANDLING
//    Short press  -> cycle measurement duration
//    Long press   -> start / stop measurement
// =====================================================================

uint8_t findDurationIndex(uint16_t d) {
  for (uint8_t i = 0; i < DURATION_OPTIONS_COUNT; i++) {
    if (DURATION_OPTIONS[i] == d) return i;
  }
  return 0;
}

void handleButton() {
  static uint32_t pressStart = 0;
  static bool     wasPressed = false;
  static bool     longFired  = false;

  bool pressed = (digitalRead(PIN_BUTTON) == LOW);   // active LOW

  if (pressed && !wasPressed) {
    // New press — start timing
    pressStart = millis();
    wasPressed = true;
    longFired  = false;
  }

  if (pressed && wasPressed && !longFired) {
    // Still pressed — check for long-press threshold
    if ((millis() - pressStart) >= BUTTON_LONG_MS) {
      longFired = true;
      // Toggle measurement
      if (g_measure.active) {
        g_measure.active = false;
        Serial.println(F("{\"event\":\"button_long\",\"action\":\"stop\"}"));
        playBuzzerMode(2);     // double beep = stopped
      } else {
        g_measure.active   = true;
        g_measure.startMs  = millis();
        g_measure.beep25 = g_measure.beep50 = g_measure.beep75 = false;
        Serial.printf("{\"event\":\"button_long\",\"action\":\"start\",\"duration\":%u}\n",
                      g_measure.duration);
        playBuzzerMode(9);     // startup jingle = started
      }
    }
  }

  if (!pressed && wasPressed) {
    // Released
    uint32_t held = millis() - pressStart;
    wasPressed = false;
    if (!longFired && held > BUTTON_SHORT_MS) {
      // Short press: cycle duration
      uint8_t idx = findDurationIndex(g_measure.duration);
      idx = (idx + 1) % DURATION_OPTIONS_COUNT;
      g_measure.duration = DURATION_OPTIONS[idx];
      Serial.printf("{\"event\":\"button_short\",\"duration\":%u}\n",
                    g_measure.duration);
      playBuzzerMode(1);       // single short beep
    }
  }
}

// =====================================================================
//  SECTION 13 : MEASUREMENT MILESTONE BEEPS (25/50/75%)
// =====================================================================

void checkMilestoneBeeps() {
  if (!g_measure.active || g_measure.duration == 0) return;
  uint32_t elapsed = (millis() - g_measure.startMs) / 1000;
  uint32_t pct = (elapsed * 100) / g_measure.duration;

  if      (pct >= 25 && !g_measure.beep25) { g_measure.beep25 = true; playBuzzerMode(1); Serial.println(F("{\"event\":\"milestone\",\"pct\":25}")); }
  else if (pct >= 50 && !g_measure.beep50) { g_measure.beep50 = true; playBuzzerMode(1); Serial.println(F("{\"event\":\"milestone\",\"pct\":50}")); }
  else if (pct >= 75 && !g_measure.beep75) { g_measure.beep75 = true; playBuzzerMode(1); Serial.println(F("{\"event\":\"milestone\",\"pct\":75}")); }

  // Auto-stop at 100%
  if (pct >= 100 && g_measure.active) {
    g_measure.active = false;
    playBuzzerMode(15);     // connection success = completion
    Serial.println(F("{\"event\":\"measure_complete\"}"));
  }
}

// =====================================================================
//  SECTION 14 : STRUCTURED SERIAL OUTPUT
//    Emits a compact JSON line every PRINT_INTERVAL_MS so the dashboard
//    serial monitor can parse and display telemetry.
// =====================================================================

void emitSerialState() {
  uint32_t now = millis();
  if (now - g_lastPrint < PRINT_INTERVAL_MS) return;
  g_lastPrint = now;

  uint32_t elapsed = g_measure.active ? (now - g_measure.startMs) / 1000 : 0;

  Serial.printf(
    "{\"type\":\"tick\",\"ts\":%lu,"
    "\"adc\":%u,\"vout\":%.3f,\"rs\":%.3f,\"ratio\":%.4f,"
    "\"nh3\":%.2f,\"co2\":%.2f,\"co\":%.2f,\"alcohol\":%.2f,"
    "\"temp\":%.1f,\"humi\":%.1f,\"dht_ok\":%d,"
    "\"rssi\":%d,\"ip\":\"%s\",\"wifi\":%d,"
    "\"meas\":%d,\"elapsed\":%lu,\"duration\":%u,"
    "\"oled\":%u,\"buzzer\":%u}\n",
    (unsigned long)now,
    g_mq.adc, g_mq.vout, g_mq.rs, g_mq.ratio,
    g_mq.gas.nh3, g_mq.gas.co2, g_mq.gas.co, g_mq.gas.alcohol,
    g_dht.temp, g_dht.humi, g_dht.ok ? 1 : 0,
    g_wifi.rssi, g_wifi.ip.toString().c_str(), g_wifi.connected ? 1 : 0,
    g_measure.active ? 1 : 0, (unsigned long)elapsed, g_measure.duration,
    g_oledMode, g_buzzerMode
  );
}

// =====================================================================
//  SECTION 15 : SETUP & MAIN LOOP
// =====================================================================

void setup() {
  // ---- Serial ----
  Serial.begin(SERIAL_BAUD);
  delay(150);
  Serial.println();
  Serial.println(F("{\"event\":\"boot\",\"project\":\"AEROMETER_MGA\",\"fw\":\"enhanced\"}"));

  // ---- Pins ----
  pinMode(PIN_BUTTON,   INPUT_PULLUP);
  pinMode(PIN_BUZZER,   OUTPUT);
  pinMode(LED_BUILTIN,  OUTPUT);
  analogReadResolution(12);       // 12-bit ADC
  analogSetAttenuation(ADC_11db); // full 0..3.3V range

  // ---- Buzzer LEDC setup ----
  // Arduino-ESP32 3.x: ledcAttach(pin, freq, resolution)
  // We try the newer API first; on older cores we fall back.
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_BUZZER, BUZZER_BASE_FREQ, BUZZER_RESOLUTION);
  // Map channel for our helper functions (use pin directly on v3)
#else
  ledcSetup(BUZZER_LEDC_CHAN, BUZZER_BASE_FREQ, BUZZER_RESOLUTION);
  ledcAttachPin(PIN_BUZZER, BUZZER_LEDC_CHAN);
#endif
  buzzerOff();

  // ---- OLED ----
  setupOled();

  // ---- DHT11 ----
  dht.begin();

  // ---- WiFi + mDNS ----
  setupWiFi();

  // ---- HTTP ----
  setupHttpRoutes();

  // ---- Boot melody (mode 9 = startup jingle) ----
  playBuzzerMode(9);

  // ---- Warmup phase (30s) with progress on OLED ----
  Serial.println(F("{\"event\":\"warmup_begin\",\"ms\":30000}"));
  uint32_t warmupStart = millis();
  while ((millis() - warmupStart) < MQ135_WARMUP_MS) {
    drawWarmupProgress(millis() - warmupStart, MQ135_WARMUP_MS);
    server.handleClient();
    delay(100);
  }
  g_warmupDone = true;
  Serial.println(F("{\"event\":\"warmup_done\"}"));

  // Take a first reading so the dashboard sees real numbers immediately.
  readMQ135();
  readDHT11();
  applyTempCompensation();
  updateDelta();

  Serial.println(F("{\"event\":\"ready\"}"));
}

void loop() {
  // 1) Handle HTTP clients
  server.handleClient();

  // 2) Read sensors on their own cadence
  readMQ135();      // oversampled internally; takes ~20ms
  if (millis() - g_lastDhtRead > DHT_READ_INTERVAL_MS) {
    g_lastDhtRead = millis();
    readDHT11();
    applyTempCompensation();
  }
  updateDelta();

  // 3) Button polling
  handleButton();

  // 4) Milestone beeps during measurement
  checkMilestoneBeeps();

  // 5) Refresh WiFi stats (also plays connection melody once)
  refreshWifiStats();

  // 6) OLED animation tick
  if (millis() - g_lastOledUpdate > OLED_UPDATE_MS) {
    g_lastOledUpdate = millis();
    g_animFrame++;
    drawOled();
  }

  // 7) Serial structured output
  emitSerialState();

  // 8) Status LED: on = WiFi OK, slow blink = AP fallback, fast = no wifi
  static uint32_t lastLed = 0;
  static bool ledState = false;
  uint32_t blinkInterval = g_wifi.connected ? 2000 : 250;
  if (millis() - lastLed > blinkInterval) {
    lastLed = millis();
    if (g_wifi.connected) {
      digitalWrite(LED_BUILTIN, HIGH);   // solid on when connected
    } else {
      ledState = !ledState;
      digitalWrite(LED_BUILTIN, ledState ? HIGH : LOW);
    }
  }

  // Yield to keep WiFi stack responsive
  delay(1);
}

// =====================================================================
//  END OF FILE — AEROMETER MGA ENHANCED FIRMWARE
// =====================================================================