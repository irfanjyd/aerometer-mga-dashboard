/*****************************************************************************
 *  ========================================================================
 *  |  AEROMETER MGA — NH3 DSP Firmware v5                                |
 *  |  KIR SMAN 1 Plampang — ECOFLAR Research Project                    |
 *  |  Cat Litter Odor Absorption Study                                   |
 *  |  Single-gas (NH3-only) research-grade signal-processing pipeline    |
 *  ========================================================================
 *
 *  ╔════════════════════════════════════════════════════════════════════╗
 *  ║  WHAT'S NEW IN v5 (vs v4)                                          ║
 *  ╠════════════════════════════════════════════════════════════════════╣
 *  ║  • NH3-only single-gas mode (CO2/CO/Alcohol = 0 in JSON)           ║
 *  ║  • 30-second warmup auto-calibrates R0 in clean ambient air        ║
 *  ║  • R0 stored in NVS (Preferences) — survives reboot                ║
 *  ║  • New /calibrate HTTP endpoint to re-run baseline                 ║
 *  ║  • 150x ADC oversampling per cycle (was 100)                       ║
 *  ║  • Triple-smoothing EMA pipeline (oversample + EMA-ADC + EMA-PPM)  ║
 *  ║  • Linear interpolation from NH3 cal table (NO power-law)          ║
 *  ║  • Dynamic temperature compensation in ONE function (no race)      ║
 *  ║  • 32-bit float throughout — 4 decimal places preserved            ║
 *  ║  • 500ms loop (2 Hz) matches dashboard polling                     ║
 *  ║  • OLED: NH3 large + Temp/Humi/WiFi/Timer (no CO2/CO/Alc)          ║
 *  ╚════════════════════════════════════════════════════════════════════╝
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
 *    Built-in LED -> GPIO 2 (WiFi status indicator)
 *
 *  DSP Pipeline (per 500ms cycle, all in ONE function for atomicity):
 *  -----------------------------------------------------------------
 *    [1] OVERSAMPLING       — 150 ADC reads, averaged (12-bit float)
 *    [2] EMA STAGE 1 (ADC)  — emaAdc = 0.15*adc + 0.85*emaAdc
 *    [3] PHYSICS             — vout, Rs, ratio = Rs/R0 (all 32-bit float)
 *    [4] LINEAR INTERP       — interpolateNh3(ratio) from CAL_TABLE
 *    [5] TEMP COMPENSATION   — PPM * (1 + 0.015*(T-20))   ← same function!
 *    [6] EMA STAGE 2 (PPM)  — emaPpm = 0.05*ppm + 0.95*emaPpm
 *
 *  The triple smoothing (oversample + EMA-ADC + EMA-PPM) yields very
 *  gradual changes (e.g. 2.10 → 2.15 → 2.22 → 2.28 ppm) — NO sawtooth.
 *
 *  Baseline Calibration Logic:
 *  -----------------------------------------------------------------
 *    During 30s warmup we sample Rs continuously and accumulate.
 *    At the end, R0 = mean(Rs_warmup) / 1.5
 *    The factor 1.5 represents the assumed Rs/R0 ratio in clean ambient
 *    air (per the NH3 cal table → 0.5 ppm = mid of 0.1-1.0 ppm range).
 *    This guarantees the device reads 0.1-1.0 ppm in clean air — NOT 0.
 *    R0 is persisted in NVS so it survives reboots.
 *
 *  HTTP API Endpoints:
 *    GET /data                 -> full JSON snapshot (see buildJson())
 *    GET /start?duration=N     -> start measurement (seconds)
 *    GET /stop                  -> stop active measurement
 *    GET /reset                 -> clear baseline (re-arm at next start)
 *    GET /calibrate             -> re-run 30s R0 baseline calibration
 *    GET /buzzer?mode=N         -> play buzzer sound N (0..15)
 *    GET /oled?mode=N           -> switch OLED animation to N (0..10)
 *
 *  /data JSON contract (must remain stable for dashboard):
 *    {
 *      "ts":      <millis>,
 *      "mq135":   { "adc","vout","rs","ratio","nh3","co2":0,"co":0,"alcohol":0 },
 *      "delta":   { "nh3","co2":0,"co":0,"alcohol":0,"ratio" },
 *      "rel":     { "nh3","co2":0,"co":0,"alcohol":0 },
 *      "amp":     { "nh3","co2":0,"co":0,"alcohol":0 },
 *      "baseline":{ "set","nh3","co2":0,"co":0,"alcohol":0,"ratio" },
 *      "dht11":   { "temp","humi","ok" },
 *      "wifi":    { "rssi","ip","connected","reconnects" },
 *      "measure": { "active","elapsed","duration" },
 *      "buzzer":  { "mode" },
 *      "oled":    { "mode" }
 *    }
 *
 *  Required Arduino Libraries:
 *    • U8g2               (OLED driver — by olikraus)
 *    • DHT sensor library (DHTesp — by beegee-tokyo)
 *    • Preferences, WiFi, WebServer, ESPmDNS, Wire (ESP32 built-in)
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
#define PIN_STATUS_LED    2       // Onboard LED — WiFi status

// ---- WiFi Credentials (jangan commit password production!) ----
#define WIFI_SSID         "iPhone"
#define WIFI_PASSWORD     "45454545"

// ---- mDNS Hostname ----
#define MDNS_HOSTNAME     "aerometer"

// ---- WiFi Stability Settings (dari v4, dipertahankan) ----
#define WIFI_CONNECT_TIMEOUT_MS  60000   // 60s connect timeout
#define WIFI_RECONNECT_RETRY_MS  3000    // 3s reconnect retry
#define WIFI_FALLBACK_AP_SSID    "Aerometer-MGA"
#define WIFI_CHECK_INTERVAL_MS   5000

// =====================================================================
//  MQ-135 SENSOR PHYSICS CONSTANTS  (sesuai megaprompt v5)
// =====================================================================
#define MQ135_RL              10.0    // Load resistor (kΩ) — voltage divider bottom
#define MQ135_R0_DEFAULT      26.68   // Default clean-air Rs (kΩ) — calibrated at runtime
#define MQ135_VCC_SENSOR      5.0     // MQ-135 supply voltage (5V heater)
#define MQ135_VREF_ADC        3.3     // ESP32 ADC reference voltage
#define MQ135_ADC_MAX         4095.0  // 12-bit ADC full-scale count
#define MQ135_WARMUP_MS       30000   // 30-second warmup / R0 calibration period
#define MQ135_SAMPLE_COUNT    150     // 150x oversampling per cycle (v5: was 100)
#define MQ135_SAMPLE_DELAY_US 200     // Microseconds between ADC samples
#define MQ135_EMA_ADC_ALPHA   0.15    // Stage-1 EMA on ADC value (α=0.15)
#define MQ135_EMA_PPM_ALPHA   0.05    // Stage-2 EMA on PPM value (α=0.05)
#define MQ135_LOOP_MS         500     // Sample rate: 500ms (2 Hz)

// =====================================================================
//  BASELINE CALIBRATION CONSTANTS
// =====================================================================
//  During 30s warmup we sample Rs continuously. At the end we set
//  R0 = mean(Rs_warmup) / CAL_CLEAN_AIR_RATIO
//
//  The factor 1.5 represents the assumed Rs/R0 in clean ambient air
//  (per NH3 cal table → 0.5 ppm = midpoint of 0.1-1.0 ppm requirement).
//  This guarantees baseline reads 0.1-1.0 ppm in clean air, NOT 0.
#define CAL_CLEAN_AIR_RATIO   1.5

// =====================================================================
//  DYNAMIC TEMPERATURE COMPENSATION (DHT11)
// =====================================================================
//  PPM_Kompensasi = PPM_Raw * (1.0 + 0.015 * (Suhu_Sekarang - 20.0))
//  • Suhu_Sekarang = current temperature from DHT11 (°C)
//  • 20.0          = reference calibration temperature (°C)
//  • 0.015         = compensation coefficient per °C (1.5% per °C)
#define TEMP_REF_C            20.0
#define TEMP_COEFF            0.015

// =====================================================================
//  NH3 CALIBRATION TABLE (Linear Interpolation — NOT power-law!)
//  Power-law amplifies noise exponentially; linear interp is stable.
//  Table is sorted DESCENDING by ratio (high Rs/R0 = clean → low ppm).
// =====================================================================
struct CalPoint { float ratio; float ppm; };
static const CalPoint NH3_CAL_TABLE[] = {
  { 2.0,   0.1   },   // very clean air
  { 1.5,   0.5   },   // clean room
  { 1.2,   1.0   },   // typical indoor
  { 1.0,   2.0   },   // baseline (R0 calibration point)
  { 0.9,   3.0   },   // slight odor
  { 0.8,   5.0   },   // light odor (detection threshold)
  { 0.7,   8.0   },   // moderate odor
  { 0.6,   15.0  },   // cat litter odor
  { 0.5,   25.0  },   // strong odor
  { 0.4,   50.0  },   // intense
  { 0.3,   100.0 },   // max range
};
#define NH3_CAL_TABLE_SIZE  (sizeof(NH3_CAL_TABLE) / sizeof(CalPoint))

// ---- DHT11 Settings ----
#define DHT_READ_INTERVAL_MS 2500

// ---- OLED SH1106 1.3" 128x64 ----
#define OLED_ADDR         0x3C
#define OLED_WIDTH        128
#define OLED_HEIGHT       64
#define OLED_UPDATE_MS    150   // refresh cadence for animation loop

// ---- Buzzer / LEDC PWM ----
#define BUZZER_LEDC_CHAN  0
#define BUZZER_RESOLUTION 8       // 8-bit resolution (0..255 duty)
#define BUZZER_BASE_FREQ  2000    // notional; we change frequency per-note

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
#define NVS_NAMESPACE     "aerometer"  // Preferences namespace
#define NVS_KEY_R0        "r0_v5"      // key for calibrated R0

// =====================================================================
//  SECTION 2 : INCLUDES
// =====================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <Wire.h>
#include <Preferences.h>          // NVS persistence for R0
#include <U8g2lib.h>              // OLED display driver
#include <DHTesp.h>               // DHT11 temperature/humidity sensor
#include <math.h>

// =====================================================================
//  SECTION 3 : GLOBAL OBJECTS & STATE
// =====================================================================

// ---- OLED (SH1106 128x64, hardware I2C via U8g2) ----
U8G2_SH1106_128X64_NONAME_F_HW_I2C g_oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);

// ---- DHT11 sensor (DHTesp library) ----
DHTesp g_dht;

// ---- HTTP server ----
WebServer g_server(HTTP_PORT);

// ---- NVS Preferences (R0 persistence) ----
Preferences g_prefs;

// =====================================================================
//  DSP STATE — semua bilangan float 32-bit (NO integer rounding!)
// =====================================================================
float    g_r0_calibrated     = MQ135_R0_DEFAULT;   // Loaded from NVS at boot
float    g_emaAdc            = 0.0f;               // Stage-1 EMA on ADC value
float    g_emaPpm            = 0.0f;               // Stage-2 EMA on PPM value
bool     g_emaInit           = false;              // EMA initialization flag

// Latest sensor values (untuk JSON output — semua float)
float    g_adc_avg           = 0.0f;               // 150-sample averaged ADC
float    g_vout              = 0.0f;               // Voltage at ADC pin (V)
float    g_rs                = 0.0f;               // Sensor resistance (kΩ)
float    g_ratio             = 1.0f;               // Rs/R0 (dimensionless)
float    g_nh3_raw           = 0.0f;               // After linear interp (pre-temp-comp)
float    g_nh3_compensated   = 0.0f;               // After temp comp (pre-EMA-stage2)
float    g_nh3_final         = 0.0f;               // Final reported NH3 (post-EMA-stage2)

// Previous-tick values (untuk delta computation)
float    g_prev_nh3          = 0.0f;
float    g_prev_ratio        = 1.0f;
bool     g_havePrev          = false;

// DHT11 state
float    g_dhtTempC          = 25.0f;              // Cached temperature (°C)
float    g_dhtHumi           = 50.0f;              // Cached humidity (%)
bool     g_dhtOk             = false;
uint32_t g_lastDhtRead       = 0;

// =====================================================================
//  CALIBRATION / WARMUP STATE
// =====================================================================
bool     g_warmupDone        = false;              // True after first boot warmup
uint32_t g_warmupStartMs     = 0;

// Calibration mode (used for both boot warmup AND /calibrate HTTP endpoint)
//   0 = inactive
//   1 = boot warmup (running)
//   2 = HTTP-triggered re-calibration (running)
uint8_t  g_calibrationMode   = 0;
uint32_t g_calibrationStart  = 0;
float    g_calibRsSum        = 0.0f;
uint32_t g_calibRsCount      = 0;

// =====================================================================
//  BASELINE (snapshot at measurement start)
// =====================================================================
bool     g_baselineSet       = false;
float    g_baselineNh3       = 0.0f;
float    g_baselineRatio     = 1.0f;

// =====================================================================
//  MEASUREMENT STATE
// =====================================================================
bool     g_measureActive     = false;
uint32_t g_measureStartMs    = 0;
uint16_t g_measureDuration   = DEFAULT_DURATION;
uint8_t  g_durationIdx       = 4;                  // default index → 3600s
// Milestone beep flags (25/50/75% of duration)
bool     g_beep25            = false;
bool     g_beep50            = false;
bool     g_beep75            = false;

// =====================================================================
//  OLED & BUZZER MODES
// =====================================================================
uint8_t  g_oledMode          = 0;
uint8_t  g_buzzerMode        = 0;
uint32_t g_lastOledUpdate    = 0;

// =====================================================================
//  WIFI STATS (termasuk reconnects counter — NEW di v5)
// =====================================================================
int32_t  g_wifiRssi          = 0;
String   g_wifiIp            = "0.0.0.0";
bool     g_wifiConnected     = false;
uint32_t g_wifiReconnects    = 0;
uint32_t g_lastWifiCheck     = 0;
bool     g_wifiMelodyPlayed  = false;
bool     g_wifiWasConnected  = false;

// =====================================================================
//  BUTTON STATE
// =====================================================================
uint8_t  g_buttonState       = HIGH;
uint8_t  g_lastButtonState   = HIGH;
uint32_t g_buttonDownMs      = 0;
bool     g_longPressFired    = false;

// =====================================================================
//  ANIMATION STATE
// =====================================================================
uint32_t g_animFrame         = 0;
uint8_t  g_autoCycleIdx      = 1;                  // start at animation 1
uint32_t g_autoCycleLastSwap = 0;

// Serial output cadence
uint32_t g_lastPrint         = 0;

// =====================================================================
//  SECTION 4 : FORWARD DECLARATIONS
// =====================================================================
void     setupWiFi();
void     setupHttpRoutes();
void     setupOled();
void     loadR0FromNvs();
void     saveR0ToNvs(float r0);

// DSP pipeline
float    readMq135AdcOversampled();                // 150x oversampling
float    interpolateNh3(float ratio);              // Linear interpolation
void     sampleAndComputeNh3();                    // THE main DSP function
void     runCalibrationStep();                     // Called per tick during calib
void     finalizeCalibration();                    // Compute R0 + save to NVS

// DHT11
void     readDht11();

// HTTP handlers
void     handleRoot();
void     handleData();
void     handleStart();
void     handleStop();
void     handleReset();
void     handleCalibrate();
void     handleBuzzer();
void     handleOled();
void     buildJson(String &out);

// Buzzer subsystem
void     setBuzzerTone(uint32_t freq, uint8_t duty);
void     buzzerOff();
void     playNote(uint32_t freq, uint32_t durationMs, uint8_t duty = 128);
void     noteGap(uint32_t gapMs = 30);
void     playBuzzerMode(uint8_t mode);

// OLED subsystem
void     drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label);
void     drawBrandingFooter();
void     drawOled();
void     oledDrawData();
void     oledDrawBall();
void     oledDrawScroll();
void     oledDrawHeart();
void     oledDrawWave();
void     oledDrawMatrixRain();
void     oledDrawSpectrum();
void     oledDrawParticleField();
void     oledDrawClock();
void     oledDrawFace();
void     oledDrawAutoCycle();

// Helpers
void     handleButton();
void     checkMilestoneBeeps();
void     emitSerialState();
void     refreshWifiStats();
float    safeDiv(float a, float b);
float    safePct(float delta, float base);
String   f4(float v);                              // 4 decimal places
String   f3(float v);                              // 3 decimal places
String   f2(float v);                              // 2 decimal places
String   formatTimeMMSS(uint32_t seconds);

// =====================================================================
//  SECTION 5 : BUZZER / SOUND PRIMITIVES
//    Low-level PWM helper functions to drive the passive buzzer.
// =====================================================================

// Set a continuous tone on the buzzer at given frequency/duty.
void setBuzzerTone(uint32_t freq, uint8_t duty) {
  if (freq == 0) {
    ledcWriteTone(BUZZER_LEDC_CHAN, 0);
    return;
  }
  // ledcWriteTone uses the channel we attach in setup()
  ledcWriteTone(BUZZER_LEDC_CHAN, freq);
  // Duty is set implicitly via ledcWriteTone to 50%; we can adjust afterwards
  ledcWrite(BUZZER_LEDC_CHAN, duty);
}

void buzzerOff() {
  ledcWriteTone(BUZZER_LEDC_CHAN, 0);
}

// Convenience: play a single note for a duration (blocking).
void playNote(uint32_t freq, uint32_t durationMs, uint8_t duty) {
  setBuzzerTone(freq, duty);
  delay(durationMs);
  buzzerOff();
}

// Brief pause between notes — keeps melodies articulate.
void noteGap(uint32_t gapMs) {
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
  playNote(2400, 80);
}

// Mode 3 — Triple beep (attention)
void buzzer_mode3_triple() {
  playNote(1800, 70);
  noteGap(50);
  playNote(2000, 70);
  noteGap(50);
  playNote(2200, 90);
}

// Mode 4 — Long beep (warning)
void buzzer_mode4_long() {
  playNote(1500, 600);
}

// Mode 5 — Ascending arpeggio (C-E-G-C)
void buzzer_mode5_ascending() {
  uint32_t notes[] = { 523, 659, 784, 1047 };
  for (int i = 0; i < 4; i++) {
    playNote(notes[i], 130);
    noteGap(40);
  }
}

// Mode 6 — Descending arpeggio (C-G-E-C)
void buzzer_mode6_descending() {
  uint32_t notes[] = { 1047, 784, 659, 523 };
  for (int i = 0; i < 4; i++) {
    playNote(notes[i], 130);
    noteGap(40);
  }
}

// Mode 7 — Siren (alternating high/low, 3 cycles)
void buzzer_mode7_siren() {
  for (int i = 0; i < 3; i++) {
    setBuzzerTone(800, 128);  delay(250);
    setBuzzerTone(1600, 128); delay(250);
  }
  buzzerOff();
}

// Mode 8 — Birthday melody (Happy Birthday opening)
void buzzer_mode8_melody() {
  // G G A G C B  — simplified Happy Birthday phrase
  uint32_t notes[] = { 784, 784, 880, 784, 1047, 988 };
  uint32_t durs[]  = { 200, 200, 400, 400, 400, 800 };
  for (int i = 0; i < 6; i++) {
    playNote(notes[i], durs[i]);
    noteGap(50);
  }
}

// Mode 9 — Imperial March (Darth Vader theme, opening motif)
void buzzer_mode9_startup() {
  // G G G Eb(F#) Bb F# G G G Eb(F#) Bb F#  (simplified)
  uint32_t notes[] = { 784, 784, 784, 740, 932, 740, 784, 784, 784, 740, 932, 740 };
  uint32_t durs[]  = { 350, 350, 280, 600, 600, 600, 350, 350, 280, 600, 600, 600 };
  for (int i = 0; i < 12; i++) {
    playNote(notes[i], durs[i]);
    noteGap(40);
  }
}

// Mode 10 — Error / buzzer harsh (3 short low tones)
void buzzer_mode10_error() {
  for (int i = 0; i < 3; i++) {
    playNote(300, 200);
    noteGap(80);
  }
}

// Mode 11 — Drone Startup (exponential 200Hz → 1200Hz sweep, 2 seconds)
void buzzer_mode11_droneStartup() {
  uint32_t steps = 80;
  for (uint32_t i = 0; i < steps; i++) {
    // Exponential curve gives a "rising engine" feel
    float t = (float)i / (float)(steps - 1);
    float freq = 200.0f * powf(6.0f, t);  // 200 → 1200 Hz
    setBuzzerTone((uint32_t)freq, 128);
    delay(25);
  }
  buzzerOff();
}

// Mode 12 — Drone Hover (200Hz carrier + 4Hz amplitude modulation, 3 seconds)
void buzzer_mode12_droneHover() {
  uint32_t durationMs = 3000;
  uint32_t stepMs     = 20;
  uint32_t steps      = durationMs / stepMs;
  for (uint32_t i = 0; i < steps; i++) {
    float t = (float)i / (float)steps;
    // 4Hz AM: amplitude oscillates 4 times per second
    float am = 0.5f + 0.5f * sinf(2.0f * M_PI * 4.0f * t);
    uint8_t duty = (uint8_t)(40 + am * 180);
    setBuzzerTone(200, duty);
    delay(stepMs);
  }
  buzzerOff();
}

// Mode 13 — Sci-Fi Laser (linear 2400Hz → 200Hz descending sweep, 500ms)
void buzzer_mode13_laser() {
  uint32_t steps = 50;
  for (uint32_t i = 0; i < steps; i++) {
    float t = (float)i / (float)(steps - 1);
    float freq = 2400.0f - t * 2200.0f;   // 2400 → 200 Hz
    setBuzzerTone((uint32_t)freq, 128);
    delay(10);
  }
  buzzerOff();
}

// Mode 14 — R2-D2 Style (8 random beeps 600-2600Hz)
void buzzer_mode14_r2d2() {
  randomSeed(micros());
  for (int i = 0; i < 8; i++) {
    uint32_t freq = random(600, 2600);
    uint32_t dur  = random(60, 200);
    uint8_t  duty = random(80, 200);
    playNote(freq, dur, duty);
    noteGap(random(20, 80));
  }
}

// Mode 15 — Connection Success (C5-E5-G5 major arpeggio)
void buzzer_mode15_connection() {
  uint32_t notes[] = { 523, 659, 784, 1047 };   // C5 E5 G5 C6
  for (int i = 0; i < 4; i++) {
    playNote(notes[i], 130);
    noteGap(40);
  }
}

// Dispatch — call the requested buzzer mode.
void playBuzzerMode(uint8_t mode) {
  switch (mode) {
    case 0:  buzzer_mode0_silence();       break;
    case 1:  buzzer_mode1_beep();          break;
    case 2:  buzzer_mode2_double();        break;
    case 3:  buzzer_mode3_triple();        break;
    case 4:  buzzer_mode4_long();          break;
    case 5:  buzzer_mode5_ascending();     break;
    case 6:  buzzer_mode6_descending();    break;
    case 7:  buzzer_mode7_siren();         break;
    case 8:  buzzer_mode8_melody();        break;
    case 9:  buzzer_mode9_startup();       break;
    case 10: buzzer_mode10_error();        break;
    case 11: buzzer_mode11_droneStartup(); break;
    case 12: buzzer_mode12_droneHover();   break;
    case 13: buzzer_mode13_laser();        break;
    case 14: buzzer_mode14_r2d2();         break;
    case 15: buzzer_mode15_connection();   break;
    default: buzzerOff();                  break;
  }
}

// =====================================================================
//  SECTION 7 : OLED HELPERS
// =====================================================================

// 30-second warmup / calibration progress bar with NH3-specific label.
// label is displayed at the top (e.g. "WARMUP" or "CALIBRATE").
void drawWarmupProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label) {
  g_oled.clearBuffer();
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(4, 12, "AEROMETER MGA  v5");
  g_oled.drawStr(4, 28, label);

  // Progress bar
  uint8_t barX = 4, barY = 38, barW = 120, barH = 12;
  g_oled.drawFrame(barX, barY, barW, barH);
  float pct = (float)elapsedMs / (float)totalMs;
  if (pct > 1.0f) pct = 1.0f;
  g_oled.drawBox(barX + 1, barY + 1, (uint8_t)((barW - 2) * pct), barH - 2);

  // Percentage text
  char buf[24];
  snprintf(buf, sizeof(buf), "%d%%", (int)(pct * 100));
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(barX + barW + 2, barY + barH - 1, buf);

  // Status line
  uint32_t remaining = (totalMs > elapsedMs) ? (totalMs - elapsedMs) / 1000 : 0;
  snprintf(buf, sizeof(buf), "NH3 R0 calib: %lus", (unsigned long)remaining);
  g_oled.drawStr(4, 62, buf);

  g_oled.sendBuffer();
}

// Footer branding shown on most OLED screens.
void drawBrandingFooter() {
  g_oled.setFont(u8g2_font_4x6_tr);
  g_oled.drawStr(0, OLED_HEIGHT - 1, "AEROMETER MGA v5 - NH3 DSP - ECOFLAR");
}

// =====================================================================
//  SECTION 8 : OLED ANIMATION MODES (0..9 + 10=auto-cycle)
//    Mode 0 shows live NH3 data (NH3-only single-gas display).
//    All modes are NH3-only — NO CO2/CO/Alcohol shown on OLED.
// =====================================================================

// ---- Mode 0 : Data screen (NH3 large + Temp/Humi/WiFi/Timer) ----
//    Layout (128x64):
//      Row 1: "NH3" label + large value (right-aligned)
//      Row 2: Temperature + Humidity
//      Row 3: WiFi status + RSSI
//      Row 4: Measurement timer
//      Row 5: Branding footer
void oledDrawData() {
  g_oled.clearBuffer();

  // === Row 1: NH3 label + large value ===
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 10, "NH3 ppm:");

  // Large 4-decimal value, right-aligned
  char buf[20];
  snprintf(buf, sizeof(buf), "%.4f", g_nh3_final);
  g_oled.setFont(u8g2_font_10x20_tn);   // large numeric font
  int16_t w = g_oled.getStrWidth(buf);
  g_oled.drawStr(OLED_WIDTH - w - 1, 22, buf);

  // === Row 2: Temperature + Humidity ===
  g_oled.setFont(u8g2_font_6x12_tr);
  snprintf(buf, sizeof(buf), "T:%.1fC  H:%.1f%%", g_dhtTempC, g_dhtHumi);
  g_oled.drawStr(0, 38, buf);

  // === Row 3: WiFi status + RSSI ===
  if (g_wifiConnected) {
    snprintf(buf, sizeof(buf), "WiFi:%ddBm %s",
             (int)g_wifiRssi, g_wifiIp.c_str());
  } else {
    snprintf(buf, sizeof(buf), "WiFi:OFFLINE");
  }
  g_oled.drawStr(0, 50, buf);

  // === Row 4: Measurement timer ===
  uint32_t elapsed = g_measureActive ? (millis() - g_measureStartMs) / 1000 : 0;
  snprintf(buf, sizeof(buf), "TIMER:%s / %us",
           formatTimeMMSS(elapsed).c_str(),
           (unsigned)g_measureDuration);
  g_oled.drawStr(0, 62, buf);

  g_oled.sendBuffer();
}

// ---- Mode 1 : Bouncing Ball (NH3-driven) ----
//    Ball Y-position bounces with sine; radius scales with NH3 value.
void oledDrawBall() {
  g_oled.clearBuffer();
  float t = (float)g_animFrame * 0.08f;
  int16_t cx = OLED_WIDTH / 2 + (int16_t)(sinf(t) * 30.0f);
  int16_t cy = OLED_HEIGHT / 2 + (int16_t)(cosf(t * 1.3f) * 12.0f);

  // Ball radius grows with NH3 (0.1 ppm → r=4, 25 ppm → r=18)
  float nh3Clamped = constrain(g_nh3_final, 0.1f, 100.0f);
  uint8_t r = 4 + (uint8_t)(nh3Clamped * 0.7f);
  if (r > 22) r = 22;

  g_oled.drawDisc(cx, cy, r);
  g_oled.drawCircle(cx, cy, r + 3);

  // Numeric readout
  char buf[20];
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 10, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 2 : Scrolling Marquee (NH3 value scrolls across screen) ----
void oledDrawScroll() {
  g_oled.clearBuffer();
  char buf[40];
  snprintf(buf, sizeof(buf), "  NH3 = %.4f ppm   T=%.1fC  H=%.1f%%  ",
           g_nh3_final, g_dhtTempC, g_dhtHumi);

  g_oled.setFont(u8g2_font_6x12_tr);
  int16_t strW = g_oled.getStrWidth(buf);
  int16_t offset = (int16_t)((g_animFrame * 2) % (strW + OLED_WIDTH));
  int16_t x = OLED_WIDTH - offset;
  g_oled.drawStr(x, 32, buf);
  if (x + strW > OLED_WIDTH) {
    // Wrap-around for seamless scroll
    g_oled.drawStr(x + strW, 32, buf);
  }

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 3 : Heartbeat (pulsing heart, rate scales with NH3) ----
void oledDrawHeart() {
  g_oled.clearBuffer();
  // Pulse rate: faster when NH3 higher (simulating "stress" response)
  float rate = 0.05f + g_nh3_final * 0.01f;
  float pulse = sinf((float)g_animFrame * rate);
  uint8_t size = (pulse > 0) ? 12 : 9;

  // Draw heart shape (two circles + triangle) centered on screen
  int16_t cx = OLED_WIDTH / 2;
  int16_t cy = OLED_HEIGHT / 2 - 4;
  g_oled.drawDisc(cx - 5, cy - 2, size / 2);
  g_oled.drawDisc(cx + 5, cy - 2, size / 2);
  g_oled.drawTriangle(cx - 11, cy, cx + 11, cy, cx, cy + 14);

  // Numeric readout
  char buf[20];
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 10, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 4 : Wave / Sine (rolling sine wave, amplitude scales with NH3) ----
void oledDrawWave() {
  g_oled.clearBuffer();
  float amp = constrain(g_nh3_final * 0.6f, 4.0f, 22.0f);
  float freq = 0.15f;
  float phase = (float)g_animFrame * 0.12f;

  for (int16_t x = 0; x < OLED_WIDTH; x++) {
    int16_t y = OLED_HEIGHT / 2 + (int16_t)(sinf((float)x * freq + phase) * amp);
    g_oled.drawPixel(x, y);
    // Draw a second wave 90° out of phase for depth
    int16_t y2 = OLED_HEIGHT / 2 + (int16_t)(sinf((float)x * freq + phase + 1.57f) * amp * 0.5f);
    g_oled.drawPixel(x, y2);
  }

  char buf[20];
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 10, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 5 : Matrix Rain (falling characters, NH3 controls intensity) ----
void oledDrawMatrixRain() {
  // Use persistent state via static arrays
  static int8_t  dropY[OLED_WIDTH / 4];
  static uint8_t dropChar[OLED_WIDTH / 4];
  static bool    inited = false;
  if (!inited) {
    for (int i = 0; i < OLED_WIDTH / 4; i++) {
      dropY[i] = -random(0, 30);
      dropChar[i] = random(33, 90);
    }
    inited = true;
  }

  g_oled.clearBuffer();
  g_oled.setFont(u8g2_font_4x6_tr);

  // Drop speed scales mildly with NH3
  float speed = 0.5f + g_nh3_final * 0.05f;
  if (speed > 3.0f) speed = 3.0f;

  for (int i = 0; i < OLED_WIDTH / 4; i++) {
    int16_t x = i * 4;
    int16_t y = dropY[i];
    if (y >= 0 && y < OLED_HEIGHT) {
      char c[2] = { (char)dropChar[i], 0 };
      g_oled.drawStr(x, y, c);
    }
    dropY[i] += (int8_t)speed;
    if (dropY[i] > OLED_HEIGHT) {
      dropY[i] = -random(0, 20);
      dropChar[i] = random(33, 90);
    }
  }

  // NH3 readout overlay (top-left, white block)
  char buf[20];
  snprintf(buf, sizeof(buf), "NH3:%.2f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawBox(0, 0, 60, 12);
  g_oled.setColorIndex(0);
  g_oled.drawStr(2, 10, buf);
  g_oled.setColorIndex(1);

  g_oled.sendBuffer();
}

// ---- Mode 6 : Spectrum Analyzer (single NH3 bar, full-width) ----
//    v5: NH3-only — single large bar (was 4 bars in v4).
void oledDrawSpectrum() {
  g_oled.clearBuffer();

  // Bar height scales logarithmically with NH3 (0.1 → 100 ppm)
  float logVal = log10f(constrain(g_nh3_final, 0.1f, 100.0f) + 0.001f);
  // Map log10(0.1) = -1 to log10(100) = 2 → bar height 0..56
  float pct = (logVal + 1.0f) / 3.0f;
  if (pct < 0.0f) pct = 0.0f;
  if (pct > 1.0f) pct = 1.0f;
  uint8_t barH = (uint8_t)(pct * (OLED_HEIGHT - 18));

  // Bar background
  g_oled.drawFrame(20, 4, 30, OLED_HEIGHT - 18);

  // Bar fill (from bottom up)
  g_oled.drawBox(21, 4 + (OLED_HEIGHT - 18 - barH), 28, barH);

  // Tick marks on side (0, 1, 5, 10, 25, 50, 100 ppm)
  g_oled.setFont(u8g2_font_4x6_tr);
  const char *ticks[] = { "100", "50", "25", "10", "5", "1", ".1" };
  for (int i = 0; i < 7; i++) {
    int16_t y = 4 + i * ((OLED_HEIGHT - 18) / 6);
    g_oled.drawPixel(18, y);
    g_oled.drawStr(0, y + 3, ticks[i]);
  }

  // Numeric readout (right of bar)
  char buf[20];
  snprintf(buf, sizeof(buf), "NH3");
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(60, 14, buf);
  snprintf(buf, sizeof(buf), "%.4f", g_nh3_final);
  g_oled.drawStr(60, 30, buf);
  snprintf(buf, sizeof(buf), "ppm");
  g_oled.drawStr(60, 44, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 7 : Particle Field (drifting particles, count scales with NH3) ----
void oledDrawParticleField() {
  static int8_t  px[36], py[36];
  static int8_t  pvx[36], pvy[36];
  static bool    inited = false;
  if (!inited) {
    randomSeed(micros());
    for (int i = 0; i < 36; i++) {
      px[i]  = random(0, OLED_WIDTH);
      py[i]  = random(0, OLED_HEIGHT);
      pvx[i] = random(-1, 2);
      pvy[i] = random(-1, 2);
    }
    inited = true;
  }

  g_oled.clearBuffer();

  // Number of active particles scales with NH3 (0.1 ppm → 4, 25 ppm → 36)
  float nh3Clamped = constrain(g_nh3_final, 0.1f, 25.0f);
  int activeCount = 4 + (int)(nh3Clamped * 1.28f);
  if (activeCount > 36) activeCount = 36;

  for (int i = 0; i < activeCount; i++) {
    px[i] += pvx[i];
    py[i] += pvy[i];
    // Wrap-around at screen edges
    if (px[i] < 0) px[i] = OLED_WIDTH - 1;
    if (px[i] >= OLED_WIDTH) px[i] = 0;
    if (py[i] < 0) py[i] = OLED_HEIGHT - 1;
    if (py[i] >= OLED_HEIGHT) py[i] = 0;
    g_oled.drawPixel(px[i], py[i]);
    // Larger particles for higher NH3
    if (i % 4 == 0) g_oled.drawPixel(px[i] + 1, py[i]);
  }

  char buf[20];
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 10, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 8 : Digital Clock (large uptime + NH3 corner readout) ----
void oledDrawClock() {
  g_oled.clearBuffer();

  uint32_t uptime = millis() / 1000;
  uint32_t hh = uptime / 3600;
  uint32_t mm = (uptime % 3600) / 60;
  uint32_t ss = uptime % 60;

  // Large HH:MM:SS centered
  char buf[16];
  snprintf(buf, sizeof(buf), "%02u:%02u:%02u",
           (unsigned)hh, (unsigned)mm, (unsigned)ss);
  g_oled.setFont(u8g2_font_fub17_tn);
  int16_t w = g_oled.getStrWidth(buf);
  g_oled.drawStr((OLED_WIDTH - w) / 2, 36, buf);

  // Uptime label
  g_oled.setFont(u8g2_font_4x6_tr);
  g_oled.drawStr((OLED_WIDTH - 36) / 2, 46, "UPTIME");

  // NH3 readout in corner
  g_oled.setFont(u8g2_font_6x12_tr);
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.drawStr(0, 10, buf);

  // Temp/Humi in other corner
  snprintf(buf, sizeof(buf), "%.0fC %.0f%%", g_dhtTempC, g_dhtHumi);
  int16_t w2 = g_oled.getStrWidth(buf);
  g_oled.drawStr(OLED_WIDTH - w2 - 1, 10, buf);

  drawBrandingFooter();
  g_oled.sendBuffer();
}

// ---- Mode 9 : Face / Eyes (two eyes with random gaze + blink) ----
void oledDrawFace() {
  g_oled.clearBuffer();

  // Blink every ~3 seconds for 150ms
  bool blinking = ((g_animFrame % 60) < 3);

  // Eye positions (centers)
  int16_t lex = 32, rex = 96, ey = 22;
  uint8_t eyeW = 18, eyeH = 14;

  // Eye outline
  g_oled.drawEllipse(lex, ey, eyeW, eyeH);
  g_oled.drawEllipse(rex, ey, eyeW, eyeH);

  if (blinking) {
    // Closed eyes — draw line
    g_oled.drawLine(lex - eyeW, ey, lex + eyeW, ey);
    g_oled.drawLine(rex - eyeW, ey, rex + eyeW, ey);
  } else {
    // Pupil gaze — random every ~30 frames, drifts based on NH3
    static int8_t gx = 0, gy = 0;
    if (g_animFrame % 30 == 0) {
      gx = random(-3, 4);
      gy = random(-2, 3);
    }
    g_oled.drawDisc(lex + gx, ey + gy, 3);
    g_oled.drawDisc(rex + gx, ey + gy, 3);
  }

  // Mouth — smile arc (curves up when NH3 low, down when high)
  // U8g2 drawArc(x, y, rad, start, end) iterates start..end (mod 256):
  //   0=right, 64=top, 128=left, 192=bottom (CCW in math / CW on screen)
  int16_t mx = OLED_WIDTH / 2;
  int16_t my = 48;
  uint8_t smileR = 12;
  if (g_nh3_final < 5.0f) {
    // Smile (bottom-half arc ⌣): from left=128 through bottom=192 to right=0
    g_oled.drawArc(mx, my, smileR, 128, 0);
  } else if (g_nh3_final < 15.0f) {
    // Neutral — horizontal line
    g_oled.drawLine(mx - smileR, my, mx + smileR, my);
  } else {
    // Frown (top-half arc ⌢): from right=0 through top=64 to left=128
    g_oled.drawArc(mx, my, smileR, 0, 128);
  }

  // NH3 readout
  char buf[20];
  snprintf(buf, sizeof(buf), "NH3 %.3f", g_nh3_final);
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(0, 62, buf);

  g_oled.sendBuffer();
}

// ---- Mode 10 : Auto-Cycle (swaps through modes 1..9 every 5 seconds) ----
void oledDrawAutoCycle() {
  uint32_t now = millis();
  if (now - g_autoCycleLastSwap > AUTOCYCLE_INTERVAL_MS) {
    g_autoCycleLastSwap = now;
    g_autoCycleIdx++;
    if (g_autoCycleIdx > 9) g_autoCycleIdx = 1;
  }
  switch (g_autoCycleIdx) {
    case 1: oledDrawBall();           break;
    case 2: oledDrawScroll();         break;
    case 3: oledDrawHeart();          break;
    case 4: oledDrawWave();           break;
    case 5: oledDrawMatrixRain();     break;
    case 6: oledDrawSpectrum();       break;
    case 7: oledDrawParticleField();  break;
    case 8: oledDrawClock();          break;
    case 9: oledDrawFace();           break;
    default: oledDrawData();          break;
  }
}

// Dispatch — call the currently-selected OLED animation.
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
//  SECTION 9 : SENSOR DSP PIPELINE  (NH3-Only, Triple-Smoothing)
//
//  Pipeline overview (runs every 500ms, ALL stages in sampleAndComputeNh3):
//
//    [1] OVERSAMPLING
//        Sample MQ-135 ADC 150 times, average to rawAdcAvg (12-bit float).
//        ESP32 ADC noise is reduced by sqrt(150) ≈ 12.2x.
//
//    [2] EMA STAGE 1 (on ADC value, α=0.15)
//        emaAdc = 0.15*rawAdcAvg + 0.85*emaAdc
//        Smooths the ADC reading BEFORE any physics conversion.
//
//    [3] PHYSICS CONVERSION (all in float, no integer rounding)
//        vout  = (emaAdc / 4095.0) * 3.3         // ADC counts → voltage
//        rs    = 10.0 * (5.0 - vout) / vout      // Voltage divider → Rs (kΩ)
//        ratio = rs / g_r0_calibrated             // Rs/R0 (dimensionless)
//
//    [4] LINEAR INTERPOLATION (NH3 calibration table)
//        nh3_raw = interpolateNh3(ratio)
//        Power-law is NOT used — it amplifies noise exponentially.
//
//    [5] TEMPERATURE COMPENSATION (in this SAME function — no race)
//        nh3_compensated = nh3_raw * (1.0 + 0.015 * (tempC - 20.0))
//        Uses cached DHT11 temperature. Done here to prevent race
//        conditions if temperature changes between separate calls.
//
//    [6] EMA STAGE 2 (on PPM, α=0.05)
//        emaPpm = 0.05*nh3_compensated + 0.95*emaPpm
//        Final smoothing — gives gradual changes, NO sawtooth.
//
//  The triple smoothing (oversample + EMA-ADC + EMA-PPM) captures
//  micro-changes (2.10 → 2.15 → 2.22 → 2.28 ppm) without spikes.
// =====================================================================

// ---- Helper: Read MQ-135 ADC with 150x oversampling ----
//  Returns float (12-bit ADC value, 0..4095) — averaged over 150 reads.
//  The averaging reduces ESP32 ADC white noise by sqrt(150) ≈ 12.2x.
float readMq135AdcOversampled() {
  uint32_t sum = 0;
  for (int i = 0; i < MQ135_SAMPLE_COUNT; i++) {
    sum += (uint32_t)analogRead(PIN_MQ135);
    delayMicroseconds(MQ135_SAMPLE_DELAY_US);
  }
  return (float)sum / (float)MQ135_SAMPLE_COUNT;
}

// ---- Helper: Linear interpolation from NH3 calibration table ----
//  Table is sorted DESCENDING by ratio (clean air has high ratio → low ppm).
//  We find the two bracketing points and linearly interpolate between them.
//  Outside the table range, we clamp to the nearest endpoint.
//
//  Why linear (not power-law)?
//    Power-law:  ppm = a * pow(ratio, b)
//      → Derivative = a*b*pow(ratio, b-1) which amplifies noise at low ratios.
//    Linear:     ppm = p0 + t*(p1-p0)
//      → Constant slope between points — noise passes through unchanged.
float interpolateNh3(float ratio) {
  // Clamp outside the table
  if (ratio >= NH3_CAL_TABLE[0].ratio) {
    return NH3_CAL_TABLE[0].ppm;                  // very clean air (≤ 0.1 ppm)
  }
  if (ratio <= NH3_CAL_TABLE[NH3_CAL_TABLE_SIZE - 1].ratio) {
    return NH3_CAL_TABLE[NH3_CAL_TABLE_SIZE - 1].ppm;  // max range (≥ 100 ppm)
  }

  // Find the bracketing interval (table is descending in ratio)
  for (int i = 0; i < NH3_CAL_TABLE_SIZE - 1; i++) {
    float r0 = NH3_CAL_TABLE[i].ratio;
    float r1 = NH3_CAL_TABLE[i + 1].ratio;
    if (ratio <= r0 && ratio >= r1) {
      float p0 = NH3_CAL_TABLE[i].ppm;
      float p1 = NH3_CAL_TABLE[i + 1].ppm;
      // Linear interpolation factor
      float t = (ratio - r0) / (r1 - r0);
      return p0 + t * (p1 - p0);
    }
  }
  // Fallback (should never reach here)
  return NH3_CAL_TABLE[NH3_CAL_TABLE_SIZE - 1].ppm;
}

// =====================================================================
//  THE MAIN DSP FUNCTION — atomic, all 6 stages in one call
//  This prevents race conditions between ADC sampling, temp reading,
//  and gas calculation. Called every 500ms from loop().
// =====================================================================
void sampleAndComputeNh3() {
  // ============================================================
  //  STAGE 1: 150x OVERSAMPLING
  //  Average 150 ADC reads to suppress ESP32 ADC noise.
  //  Result: rawAdcAvg (12-bit float, 0..4095)
  // ============================================================
  float rawAdc = readMq135AdcOversampled();
  g_adc_avg = rawAdc;

  // ============================================================
  //  STAGE 2: EMA STAGE 1 — on ADC value (α = 0.15)
  //  emaAdc = 0.15 * rawAdc + 0.85 * emaAdc
  //  First-order low-pass filter on the raw ADC reading.
  //  α=0.15 gives a time constant ≈ 6 samples (~3 seconds at 2 Hz).
  // ============================================================
  if (!g_emaInit) {
    // First call — initialize EMA with current reading (no history yet)
    g_emaAdc = rawAdc;
    g_emaPpm = 0.5f;                 // initial PPM guess (clean air baseline)
    g_emaInit = true;
  } else {
    g_emaAdc = MQ135_EMA_ADC_ALPHA * rawAdc
             + (1.0f - MQ135_EMA_ADC_ALPHA) * g_emaAdc;
  }

  // ============================================================
  //  STAGE 3: PHYSICS CONVERSION (all 32-bit float, NO rounding)
  //
  //  vout  = (emaAdc / 4095.0) * 3.3
  //          ADC count → voltage at ADC pin (ESP32 VREF = 3.3V)
  //
  //  rs    = RL * (VCC - vout) / vout
  //          Standard voltage divider inversion.
  //          RL = 10 kΩ (load resistor)
  //          VCC = 5.0 V (MQ-135 heater supply)
  //
  //  ratio = rs / R0
  //          Rs/R0 dimensionless ratio. R0 is the calibrated clean-air
  //          resistance loaded from NVS (or MQ135_R0_DEFAULT on first boot).
  // ============================================================
  g_vout = (g_emaAdc / MQ135_ADC_MAX) * MQ135_VREF_ADC;
  // Guard against divide-by-zero (open sensor / disconnected)
  if (g_vout < 0.001f) g_vout = 0.001f;
  g_rs   = MQ135_RL * (MQ135_VCC_SENSOR - g_vout) / g_vout;
  g_ratio = g_rs / g_r0_calibrated;

  // ============================================================
  //  STAGE 4: LINEAR INTERPOLATION from NH3 calibration table
  //  NOT power-law — power-law amplifies noise exponentially.
  //  Linear interp passes noise through unchanged (constant slope).
  // ============================================================
  g_nh3_raw = interpolateNh3(g_ratio);

  // ============================================================
  //  STAGE 5: DYNAMIC TEMPERATURE COMPENSATION (DHT11)
  //
  //  PPM_Kompensasi = PPM_Raw * (1.0 + 0.015 * (Suhu - 20.0))
  //
  //  • Suhu = current DHT11 temperature (°C, cached in g_dhtTempC)
  //  • 20.0 = reference calibration temperature
  //  • 0.015 = 1.5% per °C compensation coefficient
  //
  //  CRITICAL: This is done in THIS function (not a separate call) to
  //  prevent race conditions if temperature changes between calls.
  //  Both NH3 and temperature are sampled in atomic snapshot.
  // ============================================================
  float tempC = g_dhtTempC;          // cached DHT11 reading
  float compFactor = 1.0f + TEMP_COEFF * (tempC - TEMP_REF_C);
  g_nh3_compensated = g_nh3_raw * compFactor;

  // ============================================================
  //  STAGE 6: EMA STAGE 2 — on PPM value (α = 0.05)
  //  emaPpm = 0.05 * nh3_compensated + 0.95 * emaPpm
  //  Final-stage smoothing — very slow filter for stable readout.
  //  α=0.05 gives a time constant ≈ 20 samples (~10 seconds at 2 Hz).
  //  This is the second half of "triple smoothing" — combined with
  //  150x oversampling and EMA-ADC, it eliminates sawtooth artifacts.
  // ============================================================
  if (!g_emaInit) {
    // (Already initialized above, but defensive)
    g_emaPpm = g_nh3_compensated;
  } else {
    g_emaPpm = MQ135_EMA_PPM_ALPHA * g_nh3_compensated
             + (1.0f - MQ135_EMA_PPM_ALPHA) * g_emaPpm;
  }

  // Final reported NH3 value (4 decimal places in JSON output)
  g_nh3_final = g_emaPpm;

  // ============================================================
  //  CALIBRATION ACCUMULATOR
  //  If we're inside the 30-second warmup / /calibrate cycle,
  //  accumulate Rs samples for the R0 calculation at the end.
  // ============================================================
  if (g_calibrationMode != 0) {
    g_calibRsSum   += g_rs;
    g_calibRsCount += 1;
  }
}

// =====================================================================
//  CALIBRATION FINALIZATION — compute R0 from accumulated Rs samples
//
//  R0 = mean(Rs_samples) / CAL_CLEAN_AIR_RATIO
//
//  The factor 1.5 represents the assumed Rs/R0 ratio in clean ambient
//  air (per NH3 cal table → 0.5 ppm = midpoint of 0.1-1.0 ppm range).
//  This guarantees the device reads 0.1-1.0 ppm in clean air — NOT 0.
//
//  R0 is then persisted to NVS so it survives reboots.
// =====================================================================
void finalizeCalibration() {
  if (g_calibRsCount == 0) {
    // No samples collected — keep existing R0 (shouldn't happen)
    g_calibrationMode = 0;
    return;
  }
  float meanRs = g_calibRsSum / (float)g_calibRsCount;
  g_r0_calibrated = meanRs / CAL_CLEAN_AIR_RATIO;

  // Sanity bounds: R0 should be within 1.0 .. 200.0 kΩ for MQ-135
  if (g_r0_calibrated < 1.0f)        g_r0_calibrated = 1.0f;
  if (g_r0_calibrated > 200.0f)      g_r0_calibrated = 200.0f;

  // Persist to NVS
  saveR0ToNvs(g_r0_calibrated);

  // Reset EMA pipeline so new R0 takes effect immediately
  g_emaInit = false;

  Serial.println(F("[CALIB] R0 recalibrated:"));
  Serial.print  (F("  mean Rs    = ")); Serial.println(meanRs, 4);
  Serial.print  (F("  new R0     = ")); Serial.println(g_r0_calibrated, 4);
  Serial.print  (F("  samples    = ")); Serial.println(g_calibRsCount);

  // Reset accumulator
  g_calibRsSum   = 0.0f;
  g_calibRsCount = 0;
  g_calibrationMode = 0;
  g_warmupDone = true;

  // Play success melody
  playBuzzerMode(15);
}

// Per-tick calibration step (called from loop when g_calibrationMode != 0)
void runCalibrationStep() {
  uint32_t elapsed = millis() - g_calibrationStart;
  if (elapsed >= MQ135_WARMUP_MS) {
    finalizeCalibration();
  }
}

// =====================================================================
//  SECTION 10 : NVS PERSISTENCE for R0
//  R0 is stored in NVS (Preferences namespace "aerometer").
//  Survives reboots — no need to re-calibrate every power-cycle.
// =====================================================================

void loadR0FromNvs() {
  g_prefs.begin(NVS_NAMESPACE, true);     // read-only
  g_r0_calibrated = g_prefs.getFloat(NVS_KEY_R0, MQ135_R0_DEFAULT);
  g_prefs.end();

  Serial.print(F("[NVS] Loaded R0 = "));
  Serial.println(g_r0_calibrated, 4);

  // Sanity check
  if (g_r0_calibrated < 1.0f || g_r0_calibrated > 200.0f) {
    Serial.println(F("[NVS] R0 out of bounds — using default"));
    g_r0_calibrated = MQ135_R0_DEFAULT;
  }
}

void saveR0ToNvs(float r0) {
  g_prefs.begin(NVS_NAMESPACE, false);    // read-write
  g_prefs.putFloat(NVS_KEY_R0, r0);
  g_prefs.end();
  Serial.print(F("[NVS] Saved R0 = "));
  Serial.println(r0, 4);
}

// =====================================================================
//  SECTION 11 : DHT11 READING (with caching)
//  DHT11 is slow (1 reading per 2.5s max). We cache the latest reading
//  in g_dhtTempC / g_dhtHumi so the DSP pipeline always has a value.
// =====================================================================

void readDht11() {
  TempAndHumidity th = g_dht.getTempAndHumidity();
  if (g_dht.getStatus() == DHTesp::ERROR_NONE) {
    g_dhtTempC = (float)th.temperature;
    g_dhtHumi  = (float)th.humidity;
    g_dhtOk    = true;
  } else {
    // Keep last good reading — don't overwrite with NaN/error
    g_dhtOk = false;
    Serial.print(F("[DHT] Error: "));
    Serial.println(g_dht.getStatusString());
  }
}

// =====================================================================
//  SECTION 12 : HTTP API HANDLERS
// =====================================================================

void handleRoot() {
  // Tiny landing page with clickable links to endpoints.
  String html = F(
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<title>Aerometer MGA v5</title>"
    "<style>body{font-family:monospace;background:#0b0e14;color:#9be7ff;"
    "padding:20px}a{color:#00e676}h1{color:#fff}</style></head><body>"
    "<h1>AEROMETER MGA v5</h1>"
    "<p>NH3-Only DSP Firmware &mdash; KIR SMAN 1 Plampang / ECOFLAR</p>"
    "<ul>"
    "<li><a href='/data'>/data</a> &mdash; JSON sensor snapshot</li>"
    "<li><a href='/start?duration=60'>/start?duration=60</a></li>"
    "<li><a href='/stop'>/stop</a></li>"
    "<li><a href='/reset'>/reset</a> &mdash; clear baseline</li>"
    "<li><a href='/calibrate'>/calibrate</a> &mdash; re-run 30s R0 calibration</li>"
    "<li><a href='/buzzer?mode=15'>/buzzer?mode=15</a> (0..15)</li>"
    "<li><a href='/oled?mode=5'>/oled?mode=5</a>   (0..10)</li>"
    "</ul></body></html>"
  );
  g_server.send(200, "text/html", html);
}

// ---- GET /data — full JSON sensor snapshot ----
void handleData() {
  String json;
  buildJson(json);
  g_server.sendHeader("Access-Control-Allow-Origin", "*");
  g_server.send(200, "application/json", json);
}

// ---- GET /start?duration=N — start measurement for N seconds ----
void handleStart() {
  uint16_t dur = DEFAULT_DURATION;
  if (g_server.hasArg("duration")) {
    dur = (uint16_t)g_server.arg("duration").toInt();
    if (dur == 0) dur = DEFAULT_DURATION;
  }
  g_measureActive   = true;
  g_measureStartMs  = millis();
  g_measureDuration = dur;
  // Reset milestone beeps
  g_beep25 = g_beep50 = g_beep75 = false;

  // Snapshot baseline (current NH3 + ratio) for rel/amp calculations
  g_baselineNh3   = g_nh3_final;
  g_baselineRatio = g_ratio;
  g_baselineSet   = true;

  Serial.print(F("[MEAS] START duration=")); Serial.println(dur);
  g_server.send(200, "application/json", "{\"ok\":true,\"duration\":" + String(dur) + "}");
}

// ---- GET /stop — stop active measurement ----
void handleStop() {
  g_measureActive = false;
  Serial.println(F("[MEAS] STOP"));
  g_server.send(200, "application/json", "{\"ok\":true}");
}

// ---- GET /reset — clear baseline ----
void handleReset() {
  g_baselineSet   = false;
  g_baselineNh3   = 0.0f;
  g_baselineRatio = 1.0f;
  Serial.println(F("[BASE] RESET"));
  g_server.send(200, "application/json", "{\"ok\":true}");
}

// ---- GET /calibrate — re-run 30s R0 baseline calibration ----
//  Sets g_calibrationMode = 2 (HTTP-triggered). The main loop samples
//  Rs every 500ms and accumulates. After 30s, finalizeCalibration()
//  computes the new R0 and saves to NVS.
void handleCalibrate() {
  if (g_calibrationMode != 0) {
    g_server.send(409, "application/json",
                  "{\"ok\":false,\"error\":\"calibration already in progress\"}");
    return;
  }
  g_calibrationMode  = 2;             // HTTP-triggered
  g_calibrationStart = millis();
  g_calibRsSum       = 0.0f;
  g_calibRsCount     = 0;
  Serial.println(F("[CALIB] HTTP-triggered 30s R0 calibration started"));
  g_server.send(200, "application/json",
                "{\"ok\":true,\"duration_ms\":30000,\"message\":\"calibrating 30s\"}");
}

// ---- GET /buzzer?mode=N — play buzzer sound ----
void handleBuzzer() {
  uint8_t mode = 0;
  if (g_server.hasArg("mode")) {
    mode = (uint8_t)g_server.arg("mode").toInt();
  }
  if (mode > BUZZER_MODE_MAX) mode = BUZZER_MODE_MAX;
  g_buzzerMode = mode;
  Serial.print(F("[BUZZ] mode=")); Serial.println(mode);
  playBuzzerMode(mode);
  g_server.send(200, "application/json",
                "{\"ok\":true,\"mode\":" + String(mode) + "}");
}

// ---- GET /oled?mode=N — switch OLED animation ----
void handleOled() {
  uint8_t mode = 0;
  if (g_server.hasArg("mode")) {
    mode = (uint8_t)g_server.arg("mode").toInt();
  }
  if (mode > OLED_MODE_MAX) mode = OLED_MODE_MAX;
  g_oledMode = mode;
  // Reset auto-cycle when entering mode 10
  if (mode == 10) {
    g_autoCycleLastSwap = millis();
    g_autoCycleIdx = 1;
  }
  Serial.print(F("[OLED] mode=")); Serial.println(mode);
  g_server.send(200, "application/json",
                "{\"ok\":true,\"mode\":" + String(mode) + "}");
}

void setupHttpRoutes() {
  g_server.on("/",       HTTP_GET, handleRoot);
  g_server.on("/data",   HTTP_GET, handleData);
  g_server.on("/start",  HTTP_GET, handleStart);
  g_server.on("/stop",   HTTP_GET, handleStop);
  g_server.on("/reset",  HTTP_GET, handleReset);
  g_server.on("/calibrate", HTTP_GET, handleCalibrate);
  g_server.on("/buzzer", HTTP_GET, handleBuzzer);
  g_server.on("/oled",   HTTP_GET, handleOled);
  g_server.onNotFound([]() {
    g_server.send(404, "application/json", "{\"error\":\"not found\"}");
  });
  g_server.begin();
  Serial.println(F("[HTTP] Server started on port 80"));
}

// =====================================================================
//  SECTION 13 : JSON BUILDER
//  Builds the /data JSON response using String concatenation.
//  NO ArduinoJson dependency — keeps binary size smaller.
//
//  Format (exact contract — CO2/CO/Alcohol always 0 in v5):
//    {
//      "ts":      <millis>,
//      "mq135":   { "adc","vout","rs","ratio","nh3","co2":0,"co":0,"alcohol":0 },
//      "delta":   { "nh3","co2":0,"co":0,"alcohol":0,"ratio" },
//      "rel":     { "nh3","co2":0,"co":0,"alcohol":0 },
//      "amp":     { "nh3","co2":0,"co":0,"alcohol":0 },
//      "baseline":{ "set","nh3","co2":0,"co":0,"alcohol":0,"ratio" },
//      "dht11":   { "temp","humi","ok" },
//      "wifi":    { "rssi","ip","connected","reconnects" },
//      "measure": { "active","elapsed","duration" },
//      "buzzer":  { "mode" },
//      "oled":    { "mode" }
//    }
// =====================================================================

void buildJson(String &out) {
  out.reserve(900);
  out = "{";

  // ---- ts : system uptime in milliseconds ----
  out += "\"ts\":";
  out += String((uint32_t)millis());

  // ---- mq135 block : raw sensor values + NH3 (CO2/CO/Alcohol = 0) ----
  out += ",\"mq135\":{";
  out += "\"adc\":"     + String((uint16_t)g_adc_avg);
  out += ",\"vout\":"   + f4(g_vout);
  out += ",\"rs\":"     + f4(g_rs);
  out += ",\"ratio\":"  + f4(g_ratio);
  out += ",\"nh3\":"    + f4(g_nh3_final);
  out += ",\"co2\":0";
  out += ",\"co\":0";
  out += ",\"alcohol\":0";
  out += "}";

  // ---- delta block : current - previous tick ----
  float d_nh3   = g_havePrev ? (g_nh3_final - g_prev_nh3)   : 0.0f;
  float d_ratio = g_havePrev ? (g_ratio      - g_prev_ratio) : 0.0f;
  out += ",\"delta\":{";
  out += "\"nh3\":"     + f4(d_nh3);
  out += ",\"co2\":0";
  out += ",\"co\":0";
  out += ",\"alcohol\":0";
  out += ",\"ratio\":"  + f4(d_ratio);
  out += "}";

  // ---- rel block : current / baseline (relative change) ----
  float rel_nh3 = g_baselineSet ? safeDiv(g_nh3_final, g_baselineNh3) : 1.0f;
  out += ",\"rel\":{";
  out += "\"nh3\":"     + f4(rel_nh3);
  out += ",\"co2\":0";
  out += ",\"co\":0";
  out += ",\"alcohol\":0";
  out += "}";

  // ---- amp block : (current - baseline) / baseline * 100 (amplitude %) ----
  float amp_nh3 = g_baselineSet ? safePct(g_nh3_final - g_baselineNh3, g_baselineNh3) : 0.0f;
  out += ",\"amp\":{";
  out += "\"nh3\":"     + f4(amp_nh3);
  out += ",\"co2\":0";
  out += ",\"co\":0";
  out += ",\"alcohol\":0";
  out += "}";

  // ---- baseline block : snapshot at measurement start ----
  out += ",\"baseline\":{";
  out += "\"set\":"     + String(g_baselineSet ? 1 : 0);
  out += ",\"nh3\":"    + f4(g_baselineNh3);
  out += ",\"co2\":0";
  out += ",\"co\":0";
  out += ",\"alcohol\":0";
  out += ",\"ratio\":"  + f4(g_baselineRatio);
  out += "}";

  // ---- dht11 block ----
  out += ",\"dht11\":{";
  out += "\"temp\":"    + f2(g_dhtTempC);
  out += ",\"humi\":"   + f2(g_dhtHumi);
  out += ",\"ok\":"     + String(g_dhtOk ? 1 : 0);
  out += "}";

  // ---- wifi block (with reconnects counter — NEW in v5) ----
  out += ",\"wifi\":{";
  out += "\"rssi\":"       + String((int)g_wifiRssi);
  out += ",\"ip\":\""      + g_wifiIp + "\"";
  out += ",\"connected\":" + String(g_wifiConnected ? 1 : 0);
  out += ",\"reconnects\":" + String((unsigned)g_wifiReconnects);
  out += "}";

  // ---- measure block ----
  uint32_t elapsed = g_measureActive ? (millis() - g_measureStartMs) / 1000 : 0;
  out += ",\"measure\":{";
  out += "\"active\":"   + String(g_measureActive ? 1 : 0);
  out += ",\"elapsed\":" + String((unsigned)elapsed);
  out += ",\"duration\":" + String((unsigned)g_measureDuration);
  out += "}";

  // ---- buzzer & oled modes ----
  out += ",\"buzzer\":{\"mode\":" + String(g_buzzerMode) + "}";
  out += ",\"oled\":{\"mode\":"   + String(g_oledMode)   + "}";

  out += "}";
}

// =====================================================================
//  SECTION 14 : NUMERIC HELPERS
// =====================================================================

// Safe division — returns 1.0 if denominator near zero (prevents NaN in JSON)
float safeDiv(float a, float b) {
  if (fabsf(b) < 0.0001f) return 1.0f;
  return a / b;
}

// Safe percentage — returns 0.0 if base near zero
float safePct(float delta, float base) {
  if (fabsf(base) < 0.0001f) return 0.0f;
  return (delta / base) * 100.0f;
}

// Format float to 4 decimal places as String (NO integer rounding in DSP,
// only at JSON output for readability — full precision preserved internally).
String f4(float v) {
  char buf[20];
  snprintf(buf, sizeof(buf), "%.4f", (double)v);
  return String(buf);
}

// Format float to 3 decimal places
String f3(float v) {
  char buf[20];
  snprintf(buf, sizeof(buf), "%.3f", (double)v);
  return String(buf);
}

// Format float to 2 decimal places
String f2(float v) {
  char buf[20];
  snprintf(buf, sizeof(buf), "%.2f", (double)v);
  return String(buf);
}

// Format seconds as MM:SS or HH:MM:SS
String formatTimeMMSS(uint32_t seconds) {
  uint32_t hh = seconds / 3600;
  uint32_t mm = (seconds % 3600) / 60;
  uint32_t ss = seconds % 60;
  char buf[16];
  if (hh > 0) {
    snprintf(buf, sizeof(buf), "%02u:%02u:%02u",
             (unsigned)hh, (unsigned)mm, (unsigned)ss);
  } else {
    snprintf(buf, sizeof(buf), "%02u:%02u",
             (unsigned)mm, (unsigned)ss);
  }
  return String(buf);
}

// =====================================================================
//  SECTION 15 : WiFi SETUP & MAINTENANCE
//  Stability settings (kept from v4):
//    • setSleep(false)       — disable power-saving (causes drops)
//    • setAutoReconnect(true) — auto-reconnect on disconnect
//    • persistent(true)       — save credentials in NVS
//    • 60s connect timeout, 3s reconnect retry
// =====================================================================

void setupWiFi() {
  Serial.println(F("[WIFI] Connecting..."));
  Serial.print  (F("  SSID: ")); Serial.println(WIFI_SSID);

  // Stability settings — CRITICAL for reliable long-running sessions
  WiFi.setSleep(false);            // Disable power-saving (prevents random drops)
  WiFi.setAutoReconnect(true);     // Auto-reconnect on disconnect
  WiFi.persistent(true);           // Save credentials in NVS
  WiFi.mode(WIFI_STA);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  uint32_t startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED &&
         (millis() - startAttempt) < WIFI_CONNECT_TIMEOUT_MS) {
    delay(100);
    // Briefly show progress on OLED
    uint32_t elapsed = millis() - startAttempt;
    drawWarmupProgress(elapsed, WIFI_CONNECT_TIMEOUT_MS, "WIFI CONNECT");
    // Blink status LED during connect attempt
    digitalWrite(PIN_STATUS_LED, ((millis() / 250) % 2) ? HIGH : LOW);
  }

  if (WiFi.status() == WL_CONNECTED) {
    g_wifiConnected = true;
    g_wifiIp        = WiFi.localIP().toString();
    g_wifiRssi      = WiFi.RSSI();
    Serial.print  (F("[WIFI] Connected. IP="));
    Serial.print  (g_wifiIp);
    Serial.print  (F("  RSSI="));
    Serial.println(g_wifiRssi);
    digitalWrite(PIN_STATUS_LED, HIGH);    // Solid on = connected
  } else {
    Serial.println(F("[WIFI] Failed — starting softAP fallback"));
    WiFi.mode(WIFI_AP);
    WiFi.softAP(WIFI_FALLBACK_AP_SSID);
    g_wifiIp = WiFi.softAPIP().toString();
    Serial.print  (F("[WIFI] AP IP="));
    Serial.println(g_wifiIp);
    digitalWrite(PIN_STATUS_LED, LOW);
  }
}

// Periodically refresh WiFi stats and handle reconnects.
void refreshWifiStats() {
  uint32_t now = millis();
  if (now - g_lastWifiCheck < WIFI_CHECK_INTERVAL_MS) return;
  g_lastWifiCheck = now;

  bool connectedNow = (WiFi.status() == WL_CONNECTED);

  if (connectedNow) {
    g_wifiConnected = true;
    g_wifiRssi      = WiFi.RSSI();
    g_wifiIp        = WiFi.localIP().toString();
    digitalWrite(PIN_STATUS_LED, HIGH);

    // One-shot connection-success melody
    if (!g_wifiMelodyPlayed) {
      g_wifiMelodyPlayed = true;
      playBuzzerMode(15);
      Serial.println(F("[WIFI] Connection success melody played"));
    }
  } else {
    g_wifiConnected = false;
    digitalWrite(PIN_STATUS_LED, ((now / 250) % 2) ? HIGH : LOW);  // blink

    // Detect disconnect → increment reconnects counter
    if (g_wifiWasConnected) {
      g_wifiReconnects++;
      g_wifiWasConnected = false;
      Serial.print  (F("[WIFI] Disconnected! Reconnects="));
      Serial.println(g_wifiReconnects);
    }
    // WiFi.setAutoReconnect(true) handles the actual reconnection attempt.
  }

  g_wifiWasConnected = connectedNow;
}

// =====================================================================
//  SECTION 16 : BUTTON HANDLING
//  Short press  → cycle measurement duration (60 / 300 / 600 / 1800 / 3600 s)
//  Long press   → toggle measurement (start/stop)
// =====================================================================

void handleButton() {
  g_buttonState = digitalRead(PIN_BUTTON);
  uint32_t now = millis();

  // Detect press (HIGH → LOW transition)
  if (g_buttonState == LOW && g_lastButtonState == HIGH) {
    g_buttonDownMs   = now;
    g_longPressFired = false;
  }

  // Detect long-press while held
  if (g_buttonState == LOW && !g_longPressFired &&
      (now - g_buttonDownMs) >= BUTTON_LONG_MS) {
    g_longPressFired = true;
    // Toggle measurement
    if (g_measureActive) {
      g_measureActive = false;
      Serial.println(F("[BTN] Long-press: STOP measurement"));
      playBuzzerMode(1);
    } else {
      // Start with current duration selection
      g_measureActive   = true;
      g_measureStartMs  = millis();
      g_measureDuration = DURATION_OPTIONS[g_durationIdx];
      g_beep25 = g_beep50 = g_beep75 = false;
      // Snapshot baseline
      g_baselineNh3   = g_nh3_final;
      g_baselineRatio = g_ratio;
      g_baselineSet   = true;
      Serial.print  (F("[BTN] Long-press: START measurement duration="));
      Serial.println(g_measureDuration);
      playBuzzerMode(2);
    }
  }

  // Detect release (LOW → HIGH transition) — register short press only if
  // long-press was NOT already fired.
  if (g_buttonState == HIGH && g_lastButtonState == LOW) {
    uint32_t heldMs = now - g_buttonDownMs;
    if (!g_longPressFired && heldMs >= BUTTON_SHORT_MS) {
      // Short press: cycle duration
      g_durationIdx = (g_durationIdx + 1) % DURATION_OPTIONS_COUNT;
      Serial.print  (F("[BTN] Short-press: duration="));
      Serial.println(DURATION_OPTIONS[g_durationIdx]);
      playBuzzerMode(1);
    }
  }

  g_lastButtonState = g_buttonState;
}

// =====================================================================
//  SECTION 17 : MEASUREMENT MILESTONE BEEPS
//  Plays a short beep at 25% / 50% / 75% of duration; auto-stop + melody
//  at 100%. Non-blocking — checks elapsed vs duration each tick.
// =====================================================================

void checkMilestoneBeeps() {
  if (!g_measureActive) return;

  uint32_t elapsed = (millis() - g_measureStartMs) / 1000;
  uint32_t duration = g_measureDuration;
  if (duration == 0) return;

  uint32_t pct = (elapsed * 100) / duration;

  if (!g_beep25 && pct >= 25) { g_beep25 = true; playBuzzerMode(1); Serial.println(F("[MILE] 25%")); }
  if (!g_beep50 && pct >= 50) { g_beep50 = true; playBuzzerMode(1); Serial.println(F("[MILE] 50%")); }
  if (!g_beep75 && pct >= 75) { g_beep75 = true; playBuzzerMode(1); Serial.println(F("[MILE] 75%")); }

  if (elapsed >= duration) {
    Serial.println(F("[MILE] 100% — auto-stop"));
    g_measureActive = false;
    playBuzzerMode(15);   // completion melody
  }
}

// =====================================================================
//  SECTION 18 : SERIAL DEBUG OUTPUT
//  Structured JSON-like telemetry line every PRINT_INTERVAL_MS.
// =====================================================================

void emitSerialState() {
  uint32_t now = millis();
  if (now - g_lastPrint < PRINT_INTERVAL_MS) return;
  g_lastPrint = now;

  // One-line JSON-ish telemetry (NOT the same as /data — this is for serial debug)
  Serial.print(F("{\"type\":\"tick\",\"ts\":"));
  Serial.print((unsigned long)now);
  Serial.print(F(",\"nh3\":"));    Serial.print(g_nh3_final, 4);
  Serial.print(F(",\"nh3_raw\":"));Serial.print(g_nh3_raw, 4);
  Serial.print(F(",\"nh3_comp\":"));Serial.print(g_nh3_compensated, 4);
  Serial.print(F(",\"adc\":"));    Serial.print((unsigned)g_adc_avg);
  Serial.print(F(",\"vout\":"));   Serial.print(g_vout, 4);
  Serial.print(F(",\"rs\":"));     Serial.print(g_rs, 4);
  Serial.print(F(",\"ratio\":"));  Serial.print(g_ratio, 4);
  Serial.print(F(",\"r0\":"));     Serial.print(g_r0_calibrated, 4);
  Serial.print(F(",\"temp\":"));   Serial.print(g_dhtTempC, 2);
  Serial.print(F(",\"humi\":"));   Serial.print(g_dhtHumi, 2);
  Serial.print(F(",\"rssi\":"));   Serial.print((int)g_wifiRssi);
  Serial.print(F(",\"measure\":"));Serial.print(g_measureActive ? 1 : 0);
  Serial.print(F(",\"calib\":"));  Serial.print(g_calibrationMode);
  Serial.println(F("}"));
}

// =====================================================================
//  SECTION 19 : OLED HARDWARE INIT
// =====================================================================

void setupOled() {
  g_oled.begin();
  g_oled.clearBuffer();
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(8, 12, "AEROMETER MGA");
  g_oled.drawStr(20, 28, "v5 NH3 DSP");
  g_oled.drawStr(16, 44, "ECOFLAR Research");
  g_oled.drawStr(28, 60, "booting...");
  g_oled.sendBuffer();
}

// =====================================================================
//  SECTION 20 : SETUP  (called once at boot)
// =====================================================================

void setup() {
  // ---- Serial ----
  Serial.begin(SERIAL_BAUD);
  delay(200);
  Serial.println();
  Serial.println(F("======================================================"));
  Serial.println(F("  AEROMETER MGA  v5  — NH3 DSP Firmware"));
  Serial.println(F("  KIR SMAN 1 Plampang / ECOFLAR Research"));
  Serial.println(F("======================================================"));

  // ---- Status LED ----
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);

  // ---- Button ----
  pinMode(PIN_BUTTON, INPUT_PULLUP);

  // ---- ADC ----
  analogReadResolution(12);          // 12-bit ADC (0..4095)
  analogSetAttenuation(ADC_11db);    // 0..3.3V full-scale
  pinMode(PIN_MQ135, INPUT);

  // ---- OLED ----
  setupOled();

  // ---- DHT11 ----
  g_dht.setup(PIN_DHT11, DHTesp::DHT11);
  Serial.println(F("[DHT] DHT11 initialized on GPIO 32"));

  // ---- Buzzer (LEDC) ----
  // Support both Arduino-ESP32 core 2.x and 3.x
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(PIN_BUZZER, BUZZER_BASE_FREQ, BUZZER_RESOLUTION);
  #else
    ledcSetup(BUZZER_LEDC_CHAN, BUZZER_BASE_FREQ, BUZZER_RESOLUTION);
    ledcAttachPin(PIN_BUZZER, BUZZER_LEDC_CHAN);
  #endif
  buzzerOff();
  Serial.println(F("[BUZZ] Buzzer initialized on GPIO 25"));

  // ---- Load R0 from NVS (or default) ----
  loadR0FromNvs();

  // ---- Initial DHT11 read ----
  delay(500);
  readDht11();

  // ---- WiFi ----
  setupWiFi();

  // ---- mDNS ----
  if (MDNS.begin(MDNS_HOSTNAME)) {
    Serial.print  (F("[mDNS] http://"));
    Serial.print  (MDNS_HOSTNAME);
    Serial.println(F(".local/"));
    MDNS.addService("http", "tcp", 80);
  } else {
    Serial.println(F("[mDNS] Failed to start"));
  }

  // ---- HTTP routes ----
  setupHttpRoutes();

  // ---- Start 30-second warmup / R0 calibration ----
  //  Boot warmup uses calibrationMode = 1. The main loop samples Rs
  //  every 500ms and accumulates. After 30s, finalizeCalibration()
  //  computes the new R0 and saves to NVS.
  Serial.println(F("[WARMUP] Starting 30s MQ-135 warmup + R0 calibration"));
  g_calibrationMode  = 1;             // boot warmup
  g_calibrationStart = millis();
  g_calibRsSum       = 0.0f;
  g_calibRsCount     = 0;

  Serial.println(F("[SETUP] Complete. Entering main loop."));
}

// =====================================================================
//  SECTION 21 : MAIN LOOP
//
//  Timing:
//    • MQ-135 DSP cycle : every 500ms (MQ135_LOOP_MS)
//    • DHT11 read       : every 2500ms (DHT_READ_INTERVAL_MS)
//    • OLED update      : every 150ms (OLED_UPDATE_MS)
//    • WiFi stats       : every 5000ms (WIFI_CHECK_INTERVAL_MS)
//    • Serial debug     : every 1000ms (PRINT_INTERVAL_MS)
//
//  During warmup/calibration, the loop still runs the DSP so the
//  accumulator collects Rs samples. The OLED shows a progress bar.
// =====================================================================

uint32_t g_lastDspTick = 0;

void loop() {
  uint32_t now = millis();

  // ---- HTTP server (always handle) ----
  g_server.handleClient();

  // ---- DHT11 periodic read (every 2.5s) ----
  if (now - g_lastDhtRead >= DHT_READ_INTERVAL_MS) {
    g_lastDhtRead = now;
    readDht11();
  }

  // ---- DSP cycle (every 500ms) ----
  if (now - g_lastDspTick >= MQ135_LOOP_MS) {
    g_lastDspTick = now;

    // Sample + compute (atomic — all 6 DSP stages in one call)
    sampleAndComputeNh3();

    // Always update delta tracking (so /data JSON shows correct delta
    // even during calibration). This also prevents a stale-jump in delta
    // when calibration completes (R0 changes — EMA reseeds cleanly).
    g_prev_nh3   = g_nh3_final;
    g_prev_ratio = g_ratio;
    g_havePrev   = true;

    // If calibration is running, check if 30s elapsed (else normal mode)
    if (g_calibrationMode != 0) {
      runCalibrationStep();
    } else {
      // Measurement milestone beeps (only when not calibrating)
      checkMilestoneBeeps();
    }
  }

  // ---- OLED update (every 150ms) ----
  if (now - g_lastOledUpdate >= OLED_UPDATE_MS) {
    g_lastOledUpdate = now;
    g_animFrame++;

    if (g_calibrationMode != 0) {
      // Show warmup/calibration progress bar instead of normal animation
      uint32_t elapsed = now - g_calibrationStart;
      const char *label = (g_calibrationMode == 1) ? "WARMUP/CALIB" : "RECALIBRATING";
      drawWarmupProgress(elapsed, MQ135_WARMUP_MS, label);
    } else {
      drawOled();
    }
  }

  // ---- WiFi stats refresh ----
  refreshWifiStats();

  // ---- Button ----
  handleButton();

  // ---- Serial debug ----
  emitSerialState();
}
