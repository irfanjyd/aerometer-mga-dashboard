/*****************************************************************************
 *  ========================================================================
 *  |  AEROMETER MGA — NH3 DSP Firmware v5.1                              |
 *  |  KIR SMAN 1 Plampang — ECOFLAR Research Project                    |
 *  |  Cat Litter Odor Absorption Study                                   |
 *  |  Single-gas (NH3-only) research-grade signal-processing pipeline    |
 *  ========================================================================
 *
 *  ╔════════════════════════════════════════════════════════════════════╗
 *  ║  WHAT'S NEW IN v5.1 (vs v5.0)                                       ║
 *  ╠════════════════════════════════════════════════════════════════════╣
 *  ║  • NH3 cal table updated per megaprompt spec:                       ║
 *  ║      {1.0, 1.5} baseline — NOT 0, NOT 3.0 (natural clean-air)      ║
 *  ║      {0.8, 5.0}, {0.7, 10.0}, {0.6, 20.0}, {0.5, 50.0}             ║
 *  ║      {0.4, 100.0}, {0.3, 300.0} max range                          ║
 *  ║  • CAL_CLEAN_AIR_RATIO = 1.0 (R0 = mean(Rs_warmup))                ║
 *  ║      → clean-air ratio = 1.0 → reading = 1.5 ppm baseline          ║
 *  ║  • Separate warmup (30 s) + calibration (60 s) boot phases          ║
 *  ║      — total 90 s before normal operation begins                   ║
 *  ║  • Median filter (5-sample window) + spike rejection added          ║
 *  ║      to DSP pipeline (between temp comp and EMA-PPM)               ║
 *  ║  • Rate-limit (max 0.05 ppm change per 500 ms tick) — super        ║
 *  ║      smooth visualization, eliminates micro-jitter                 ║
 *  ║  • Portable LEDC buzzer API (works on Arduino-ESP32 2.x AND 3.x)   ║
 *  ║  • /calibrate HTTP endpoint triggers 60 s R0 recalibration         ║
 *  ║      (skips warmup — sensor already hot)                           ║
 *  ║  • Triple-Smoothing EMA pipeline (oversample + EMA-ADC + EMA-PPM)  ║
 *  ║      captures micro-changes (2.10 → 2.15 → 2.22 → 2.28 ppm)        ║
 *  ║  • 32-bit float throughout DSP — 4 decimal places preserved        ║
 *  ║  • 500 ms loop (2 Hz) matches dashboard polling cadence            ║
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
 *  DSP Pipeline (per 500 ms cycle, ALL stages in ONE function for atomicity):
 *  -----------------------------------------------------------------
 *    [1] OVERSAMPLING        — 150 ADC reads, averaged (12-bit float)
 *    [2] EMA STAGE 1 (ADC)   — emaAdc = 0.15*adc + 0.85*emaAdc
 *    [3] PHYSICS              — vout, Rs, ratio = Rs/R0 (all 32-bit float)
 *    [4] LINEAR INTERP        — interpolateNh3(ratio) from CAL_TABLE
 *    [5] TEMP COMPENSATION    — PPM * (1 + 0.015*(T-20))   ← same function!
 *    [M] MEDIAN + SPIKE REJ   — 5-sample median, reject > 2 ppm deviations
 *    [6] EMA STAGE 2 (PPM)   — emaPpm = 0.05*ppm + 0.95*emaPpm
 *    [7] RATE LIMIT           — |Δfinal| clamped to 0.05 ppm per tick
 *
 *  The "triple smoothing" (oversample + EMA-ADC + EMA-PPM) yields very
 *  gradual changes (e.g. 2.10 → 2.15 → 2.22 → 2.28 ppm) — NO sawtooth.
 *  The median filter + spike rejection rejects transient electrical spikes.
 *  The rate-limit (stage 7) enforces super-smooth visual transitions.
 *
 *  Boot Sequence (90 s total before normal operation):
 *  -----------------------------------------------------------------
 *    [Phase 1] WARMUP     (30 s) — MQ-135 heater stabilization
 *                                  OLED shows "WARMUP" progress bar.
 *                                  No Rs samples collected (sensor unstable).
 *    [Phase 2] CALIBRATE  (60 s) — R0 baseline calibration
 *                                  OLED shows "CALIBRATE" progress bar.
 *                                  Sample Rs every 500 ms, accumulate.
 *                                  At end: R0 = mean(Rs_samples)
 *                                  R0 persisted in NVS — survives reboots.
 *    [Phase 3] NORMAL     (continuous) — standard DSP operation
 *
 *  /calibrate HTTP endpoint triggers Phase 2 only (skips Phase 1, since
 *  the sensor is already hot). Useful for re-baselining after sensor drift.
 *
 *  Baseline Calibration Logic:
 *  -----------------------------------------------------------------
 *    During the 60 s calibration phase we sample Rs continuously and
 *    accumulate. At the end:
 *        R0 = mean(Rs_samples) / CAL_CLEAN_AIR_RATIO
 *    With CAL_CLEAN_AIR_RATIO = 1.0, this makes R0 = mean(Rs) → the
 *    clean-air Rs/R0 ratio = 1.0 → maps to 1.5 ppm in the cal table.
 *    This is the "natural clean-air reading" — NOT 0 (which would
 *    break the log ratio calculation and cause spikes when gas drops).
 *
 *  HTTP API Endpoints:
 *    GET /data                 -> full JSON snapshot (see buildJson())
 *    GET /start?duration=N     -> start measurement (seconds)
 *    GET /stop                  -> stop active measurement
 *    GET /reset                 -> clear baseline (re-arm at next start)
 *    GET /calibrate             -> re-run 60 s R0 baseline calibration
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
#define WIFI_CONNECT_TIMEOUT_MS  60000   // 60 s connect timeout
#define WIFI_RECONNECT_RETRY_MS  3000    // 3 s reconnect retry (info only — setAutoReconnect handles actual retry)
#define WIFI_FALLBACK_AP_SSID    "Aerometer-MGA"
#define WIFI_CHECK_INTERVAL_MS   5000    // Refresh WiFi stats every 5 s

// =====================================================================
//  MQ-135 SENSOR PHYSICS CONSTANTS  (sesuai megaprompt v5 spec)
// =====================================================================
#define MQ135_RL              10.0    // Load resistor (kΩ) — voltage divider bottom
#define MQ135_R0_DEFAULT      26.68   // Default clean-air Rs (kΩ) — calibrated at runtime
#define MQ135_VCC_SENSOR      5.0     // MQ-135 supply voltage (5 V heater)
#define MQ135_VREF_ADC        3.3     // ESP32 ADC reference voltage
#define MQ135_ADC_MAX         4095.0  // 12-bit ADC full-scale count
#define MQ135_SAMPLE_COUNT    150     // 150x oversampling per cycle (v5.1: was 100 in v4)
#define MQ135_SAMPLE_DELAY_US 200     // Microseconds between ADC samples
#define MQ135_EMA_ADC_ALPHA   0.15    // Stage-1 EMA on ADC value (α=0.15)
#define MQ135_EMA_PPM_ALPHA   0.05    // Stage-2 EMA on PPM value (α=0.05)
#define MQ135_LOOP_MS         500     // Sample rate: 500 ms (2 Hz)

// =====================================================================
//  WARMUP + CALIBRATION PHASE TIMINGS  (NEW in v5.1)
//  Phase 1 (WARMUP)     : MQ-135 heater stabilization (no Rs sampling)
//  Phase 2 (CALIBRATION): R0 baseline calibration (60 s of Rs sampling)
//  HTTP /calibrate      : skips Phase 1, runs Phase 2 only (sensor already hot)
// =====================================================================
#define MQ135_WARMUP_MS         30000UL   // 30 s warmup
#define MQ135_CALIBRATION_MS    60000UL   // 60 s calibration

// =====================================================================
//  BASELINE CALIBRATION CONSTANTS
// =====================================================================
//  During the 60 s calibration phase we sample Rs continuously. At the end:
//      R0 = mean(Rs_samples) / CAL_CLEAN_AIR_RATIO
//
//  With CAL_CLEAN_AIR_RATIO = 1.0, R0 = mean(Rs) → in clean air the
//  Rs/R0 ratio = 1.0 → maps to 1.5 ppm in the cal table (per spec:
//  "baseline at ratio=1.0 is 1.5 ppm — NOT 0, NOT 3.0 — natural clean-
//  air reading"). This is the FIX for the baseline-drift flaw: clean
//  room air is NEVER 0 ppm — forcing it to 0 breaks the Rs/R0 log
//  calculation, causing random spikes when gas drops.
#define CAL_CLEAN_AIR_RATIO   1.0

// =====================================================================
//  DYNAMIC TEMPERATURE COMPENSATION (DHT11)
// =====================================================================
//  PPM_Kompensasi = PPM_Raw * (1.0 + 0.015 * (Suhu_Sekarang - 20.0))
//  • Suhu_Sekarang = current temperature from DHT11 (°C)
//  • 20.0          = reference calibration temperature (°C)
//  • 0.015         = compensation coefficient per °C (1.5 % per °C)
//
//  CRITICAL: This MUST be in the SAME function as the gas calculation
//  (no race condition that causes values to drop). Both NH3 and
//  temperature are sampled in an atomic snapshot within
//  sampleAndComputeNh3().
#define TEMP_REF_C            20.0
#define TEMP_COEFF            0.015

// =====================================================================
//  MEDIAN FILTER + SPIKE REJECTION  (kept from v4, NEW position in v5.1)
//  Applied BETWEEN temperature compensation (stage 5) and EMA Stage 2
//  (stage 6). Uses a 5-sample circular buffer of NH3_Compensated values.
//  Computes the median (insertion sort). If new value differs from
//  median by more than SPIKE_THRESHOLD_PPM or 50 % of |median|, the
//  new value is rejected and the median is used instead.
// =====================================================================
#define MEDIAN_WINDOW             5
#define SPIKE_THRESHOLD_PPM       2.0     // absolute threshold (ppm)
#define SPIKE_THRESHOLD_REL       0.5     // relative threshold (50 % of |median|)

// =====================================================================
//  RATE LIMIT (Stage 7 — super smooth)
//  Max |Δfinal| per 500 ms tick. This guarantees the displayed NH3
//  value changes by at most 0.05 ppm per reading → 0.1 ppm/sec,
//  giving gradual creep up/down (no sawtooth, no micro-jitter).
// =====================================================================
#define RATE_LIMIT_PPM_PER_TICK   0.05

// =====================================================================
//  NH3 CALIBRATION TABLE (Linear Interpolation — NOT power-law!)
//  Power-law amplifies noise exponentially; linear interp is stable.
//  Table is sorted DESCENDING by ratio (high Rs/R0 = clean → low ppm).
//
//  NOTE (per megaprompt v5 spec): baseline at ratio=1.0 is 1.5 ppm
//  (NOT 0, NOT 3.0) — this is the natural clean-air reading.
//  Clean room air target: 0.1-1.0 ppm range; at the calibration
//  point (ratio=1.0) the reading is 1.5 ppm.
// =====================================================================
struct CalPoint { float ratio; float ppm; };
static const CalPoint NH3_CAL_TABLE[] = {
  { 2.0,   0.1   },   // very clean air (baseline floor)
  { 1.5,   0.5   },   // clean room
  { 1.2,   1.0   },   // typical indoor
  { 1.0,   1.5   },   // baseline (R0 calibration point) — NOT 0!
  { 0.9,   3.0   },   // slight odor
  { 0.8,   5.0   },   // light odor (odor threshold start)
  { 0.7,   10.0  },   // moderate odor
  { 0.6,   20.0  },   // strong odor (cat litter)
  { 0.5,   50.0  },   // very strong
  { 0.4,   100.0 },   // intense
  { 0.3,   300.0 },   // max range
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
#define NVS_KEY_R0        "r0_v51"     // key for calibrated R0 (v5.1)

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
//  SECTION 3 : PORTABLE LEDC BUZZER MACROS
//  Arduino-ESP32 core 2.x uses channel-based LEDC API; 3.x uses pin-based.
//  These macros abstract the difference so the same code compiles on both.
// =====================================================================
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  // Core 3.x: pin-based API
  #define BUZ_ATTACH()         ledcAttach(PIN_BUZZER, BUZZER_BASE_FREQ, BUZZER_RESOLUTION)
  #define BUZ_WRITE_TONE(freq) ledcWriteTone(PIN_BUZZER, (freq))
  #define BUZ_WRITE(duty)      ledcWrite(PIN_BUZZER, (duty))
#else
  // Core 2.x: channel-based API
  #define BUZ_ATTACH()         do { \
                                  ledcSetup(BUZZER_LEDC_CHAN, BUZZER_BASE_FREQ, BUZZER_RESOLUTION); \
                                  ledcAttachPin(PIN_BUZZER, BUZZER_LEDC_CHAN); \
                                } while (0)
  #define BUZ_WRITE_TONE(freq) ledcWriteTone(BUZZER_LEDC_CHAN, (freq))
  #define BUZ_WRITE(duty)      ledcWrite(BUZZER_LEDC_CHAN, (duty))
#endif

// =====================================================================
//  SECTION 4 : GLOBAL OBJECTS & STATE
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
//  All intermediate DSP values stored as float to preserve precision.
//  Rounding happens ONLY at JSON output (4 decimal places for readability).
// =====================================================================
float    g_r0_calibrated     = MQ135_R0_DEFAULT;   // Loaded from NVS at boot
float    g_emaAdc            = 0.0f;               // Stage-2 EMA on ADC value
float    g_emaPpm            = 0.0f;               // Stage-6 EMA on PPM value
bool     g_emaInit           = false;              // EMA initialization flag

// Latest sensor values (untuk JSON output — semua float)
float    g_adc_avg           = 0.0f;               // 150-sample averaged ADC
float    g_vout              = 0.0f;               // Voltage at ADC pin (V)
float    g_rs                = 0.0f;               // Sensor resistance (kΩ)
float    g_ratio             = 1.0f;               // Rs/R0 (dimensionless)
float    g_nh3_raw           = 0.0f;               // After linear interp (pre-temp-comp)
float    g_nh3_compensated   = 0.0f;               // After temp comp (pre-median)
float    g_nh3_median        = 0.0f;               // After median filter (pre-EMA-PPM)
float    g_nh3_ema           = 0.0f;               // After EMA Stage 2 (pre-rate-limit)
float    g_nh3_final         = 0.0f;               // Final reported NH3 (post-rate-limit)

// Previous-tick values (untuk delta computation)
float    g_prev_nh3          = 0.0f;
float    g_prev_ratio        = 1.0f;
bool     g_havePrev          = false;

// =====================================================================
//  MEDIAN FILTER STATE (5-sample circular buffer of NH3_Compensated)
//  Used by applyMedianAndSpikeRejection() between stage 5 and stage 6.
// =====================================================================
float    g_medianBuf[MEDIAN_WINDOW];
uint8_t  g_medianIdx         = 0;
uint32_t g_medianCount       = 0;     // samples accumulated (capped at MEDIAN_WINDOW)

// =====================================================================
//  DHT11 STATE
// =====================================================================
float    g_dhtTempC          = 25.0f;              // Cached temperature (°C)
float    g_dhtHumi           = 50.0f;              // Cached humidity (%)
bool     g_dhtOk             = false;
uint32_t g_lastDhtRead       = 0;

// =====================================================================
//  SYSTEM PHASE STATE (NEW in v5.1)
//  0 = NORMAL_OPERATION
//  1 = BOOT_WARMUP       (30 s — MQ-135 heater stabilization)
//  2 = BOOT_CALIBRATION  (60 s — R0 baseline calibration, follows warmup)
//  3 = HTTP_RECALIBRATE  (60 s — /calibrate triggered; skips warmup)
// =====================================================================
uint8_t  g_systemPhase       = 0;
uint32_t g_phaseStartMs      = 0;
uint32_t g_phaseDurationMs   = 0;

// Calibration accumulator (Rs samples collected during calibration phase)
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
uint8_t  g_durationIdx       = 4;                  // default index → 3600 s
// Milestone beep flags (25/50/75 % of duration)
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
// DSP cycle cadence
uint32_t g_lastDspTick       = 0;

// =====================================================================
//  SECTION 5 : FORWARD DECLARATIONS
// =====================================================================
void     setupWiFi();
void     setupHttpRoutes();
void     setupOled();
void     loadR0FromNvs();
void     saveR0ToNvs(float r0);

// DSP pipeline
float    readMq135AdcOversampled();                // 150x oversampling
float    interpolateNh3(float ratio);              // Linear interpolation
float    median5(float *buf);                      // 5-sample median (insertion sort)
float    applyMedianAndSpikeRejection(float ppm);  // Median + spike rejection
float    applyRateLimit(float current, float target); // Max 0.05 ppm/tick
void     sampleAndComputeNh3();                    // THE main DSP function (7 stages)
void     startSystemPhase(uint8_t phase);          // Begin warmup/calibration/recalib
void     runSystemPhaseStep();                     // Called per tick during phase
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
void     drawPhaseProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label);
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
void     resetDspPipeline();                       // Reset EMA + median + rate-limit state

// =====================================================================
//  SECTION 6 : BUZZER / SOUND PRIMITIVES
//    Low-level PWM helper functions to drive the passive buzzer.
//    Uses portable LEDC macros (Section 3) for 2.x / 3.x compatibility.
// =====================================================================

// Set a continuous tone on the buzzer at given frequency/duty.
void setBuzzerTone(uint32_t freq, uint8_t duty) {
  if (freq == 0) {
    BUZ_WRITE_TONE(0);
    return;
  }
  // ledcWriteTone sets the frequency AND sets duty to 50 % automatically.
  // We then override duty via ledcWrite for amplitude control.
  BUZ_WRITE_TONE(freq);
  BUZ_WRITE(duty);
}

void buzzerOff() {
  BUZ_WRITE_TONE(0);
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
//  SECTION 7 : BUZZER SOUND MODES (0..15)
//    Each mode is a self-contained function. Many block (use delay)
//    because they are short effects. The HTTP handler runs in a
//    separate task context so a brief block is acceptable.
//
//    Mode 0  : Silence / Stop
//    Mode 1  : Single short beep (acknowledgement)
//    Mode 2  : Double beep (success)
//    Mode 3  : Triple beep (attention)
//    Mode 4  : Long beep (warning)
//    Mode 5  : Ascending arpeggio (C-E-G-C)
//    Mode 6  : Descending arpeggio (C-G-E-C)
//    Mode 7  : Siren (alternating high/low, 3 cycles)
//    Mode 8  : Birthday melody (Happy Birthday opening)
//    Mode 9  : Imperial March (Darth Vader theme, opening motif)
//    Mode 10 : Error / buzzer harsh (3 short low tones)
//    Mode 11 : Drone Startup (exponential 200 Hz → 1200 Hz sweep, 2 s)
//    Mode 12 : Drone Hover (200 Hz carrier + 4 Hz amplitude modulation, 3 s)
//    Mode 13 : Sci-Fi Laser (linear 2400 Hz → 200 Hz descending sweep, 500 ms)
//    Mode 14 : R2-D2 Style (8 random beeps 600-2600 Hz)
//    Mode 15 : Connection Success (C5-E5-G5-C6 major arpeggio)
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

// Mode 11 — Drone Startup (exponential 200 Hz → 1200 Hz sweep, 2 seconds)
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

// Mode 12 — Drone Hover (200 Hz carrier + 4 Hz amplitude modulation, 3 seconds)
void buzzer_mode12_droneHover() {
  uint32_t durationMs = 3000;
  uint32_t stepMs     = 20;
  uint32_t steps      = durationMs / stepMs;
  for (uint32_t i = 0; i < steps; i++) {
    float t = (float)i / (float)steps;
    // 4 Hz AM: amplitude oscillates 4 times per second
    float am = 0.5f + 0.5f * sinf(2.0f * M_PI * 4.0f * t);
    uint8_t duty = (uint8_t)(40 + am * 180);
    setBuzzerTone(200, duty);
    delay(stepMs);
  }
  buzzerOff();
}

// Mode 13 — Sci-Fi Laser (linear 2400 Hz → 200 Hz descending sweep, 500 ms)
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

// Mode 14 — R2-D2 Style (8 random beeps 600-2600 Hz)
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

// Mode 15 — Connection Success (C5-E5-G5-C6 major arpeggio)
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
//  SECTION 8 : OLED HELPERS
// =====================================================================

// Progress bar for warmup / calibration / recalibration phases.
// label is displayed at the top (e.g. "WARMUP", "CALIBRATE", "RECALIBRATE").
void drawPhaseProgress(uint32_t elapsedMs, uint32_t totalMs, const char *label) {
  g_oled.clearBuffer();
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(4, 12, "AEROMETER MGA  v5.1");
  g_oled.drawStr(4, 28, label);

  // Progress bar (4-pixel margin around box)
  uint8_t barX = 4, barY = 38, barW = 120, barH = 12;
  g_oled.drawFrame(barX, barY, barW, barH);
  float pct = (float)elapsedMs / (float)totalMs;
  if (pct > 1.0f) pct = 1.0f;
  if (pct < 0.0f) pct = 0.0f;
  g_oled.drawBox(barX + 1, barY + 1, (uint8_t)((barW - 2) * pct), barH - 2);

  // Percentage text (right of bar)
  char buf[24];
  snprintf(buf, sizeof(buf), "%d%%", (int)(pct * 100));
  g_oled.setFont(u8g2_font_6x12_tr);
  // (text drawn to right of bar — but bar is full-width, so we draw below)
  // Draw percentage below the bar
  snprintf(buf, sizeof(buf), "%d%%  %lus / %lus",
           (int)(pct * 100),
           (unsigned long)(elapsedMs / 1000),
           (unsigned long)(totalMs / 1000));
  g_oled.drawStr(4, 62, buf);

  g_oled.sendBuffer();
}

// Footer branding shown on most OLED screens.
void drawBrandingFooter() {
  g_oled.setFont(u8g2_font_4x6_tr);
  g_oled.drawStr(0, OLED_HEIGHT - 1, "AEROMETER MGA v5.1 - NH3 DSP - ECOFLAR");
}

// =====================================================================
//  SECTION 9 : OLED ANIMATION MODES (0..9 + 10=auto-cycle)
//    Mode 0 shows live NH3 data (NH3-only single-gas display).
//    All modes are NH3-only — NO CO2/CO/Alcohol shown on OLED.
// =====================================================================

// ---- Mode 0 : Data screen (NH3 large + Temp/Humi/WiFi/Timer) ----
//    Layout (128x64):
//      Row 1: "NH3 ppm:" label + large value (right-aligned)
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

  // Blink every ~3 seconds for 150 ms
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
//  SECTION 10 : MEDIAN FILTER + SPIKE REJECTION
//  Applied BETWEEN temperature compensation (stage 5) and EMA Stage 2
//  (stage 6). Maintains a 5-sample circular buffer of NH3_Compensated
//  values and returns the median (insertion sort). If the newest value
//  differs from the median by more than SPIKE_THRESHOLD_PPM OR
//  SPIKE_THRESHOLD_REL * |median|, the new value is treated as a spike
//  and the median is returned instead.
//
//  This rejects transient electrical spikes (e.g. from power supply
//  noise or EMI) without affecting legitimate gradual changes.
// =====================================================================

// Compute median of 5 floats using insertion sort.
// (Caller must ensure buf has at least MEDIAN_WINDOW valid entries.)
float median5(float *buf) {
  float t[MEDIAN_WINDOW];
  for (int i = 0; i < MEDIAN_WINDOW; i++) t[i] = buf[i];

  // Insertion sort — efficient for small N (=5)
  for (int i = 1; i < MEDIAN_WINDOW; i++) {
    float key = t[i];
    int j = i - 1;
    while (j >= 0 && t[j] > key) {
      t[j + 1] = t[j];
      j--;
    }
    t[j + 1] = key;
  }
  return t[MEDIAN_WINDOW / 2];   // middle element (index 2 for N=5)
}

// Apply median filter + spike rejection to a new NH3_Compensated value.
// Returns: filtered PPM value to be passed to EMA Stage 2.
float applyMedianAndSpikeRejection(float ppm) {
  // Add new value to circular buffer
  g_medianBuf[g_medianIdx] = ppm;
  g_medianIdx = (g_medianIdx + 1) % MEDIAN_WINDOW;
  if (g_medianCount < MEDIAN_WINDOW) g_medianCount++;

  // If buffer not yet full, accept the value as-is (no history to compare)
  if (g_medianCount < MEDIAN_WINDOW) {
    return ppm;
  }

  // Compute median of the 5 most recent samples
  float med = median5(g_medianBuf);

  // Spike rejection: if new value is far from median, replace with median
  // Threshold = max(SPIKE_THRESHOLD_PPM, SPIKE_THRESHOLD_REL * |median|)
  // This handles both small ppm values (where 2 ppm absolute is the limit)
  // and large ppm values (where 50 % relative is the limit).
  float absMed   = fabsf(med);
  float threshold = (SPIKE_THRESHOLD_REL * absMed > SPIKE_THRESHOLD_PPM)
                    ? (SPIKE_THRESHOLD_REL * absMed)
                    : SPIKE_THRESHOLD_PPM;
  if (fabsf(ppm - med) > threshold) {
    // Spike detected — return median instead
    return med;
  }
  return ppm;
}

// =====================================================================
//  SECTION 11 : RATE LIMIT (Stage 7 — Super Smooth)
//  Limits the maximum change in the final NH3 value to RATE_LIMIT_PPM_PER_TICK
//  (0.05 ppm per 500 ms tick = 0.1 ppm/sec). This guarantees the displayed
//  value creeps up/down gradually, with NO micro-jitter or sawtooth.
//
//  Implementation: signed clamping of (target - current) to ±maxDelta.
// =====================================================================
float applyRateLimit(float current, float target) {
  float delta = target - current;
  if (delta >  RATE_LIMIT_PPM_PER_TICK) return current + RATE_LIMIT_PPM_PER_TICK;
  if (delta < -RATE_LIMIT_PPM_PER_TICK) return current - RATE_LIMIT_PPM_PER_TICK;
  return target;
}

// =====================================================================
//  SECTION 12 : SENSOR DSP PIPELINE  (NH3-Only, Triple-Smoothing + Median + Rate-Limit)
//
//  Pipeline overview (runs every 500 ms, ALL stages in sampleAndComputeNh3):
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
//    [M] MEDIAN FILTER + SPIKE REJECTION (5-sample window)
//        nh3_median = applyMedianAndSpikeRejection(nh3_compensated)
//        Rejects transient electrical spikes without affecting
//        gradual changes.
//
//    [6] EMA STAGE 2 (on PPM, α=0.05)
//        emaPpm = 0.05*nh3_median + 0.95*emaPpm
//        Final smoothing — gives gradual changes, NO sawtooth.
//
//    [7] RATE LIMIT (max 0.05 ppm/tick — super smooth)
//        nh3_final = applyRateLimit(nh3_final, emaPpm)
//        Clamps the change in the displayed value to 0.05 ppm per
//        500 ms tick → 0.1 ppm/sec max rate of change.
//
//  The triple smoothing (oversample + EMA-ADC + EMA-PPM) combined with
//  the median filter and rate-limit captures micro-changes
//  (2.10 → 2.15 → 2.22 → 2.28 ppm) without spikes or sawtooth.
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
    return NH3_CAL_TABLE[NH3_CAL_TABLE_SIZE - 1].ppm;  // max range (≥ 300 ppm)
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
//  THE MAIN DSP FUNCTION — atomic, all 7 stages in one call
//  This prevents race conditions between ADC sampling, temp reading,
//  and gas calculation. Called every 500 ms from loop().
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
    g_emaPpm = 1.5f;                 // initial PPM guess (clean air baseline)
    g_nh3_final = 1.5f;              // rate-limit starts at clean-air baseline
    g_emaInit = true;
  } else {
    g_emaAdc = MQ135_EMA_ADC_ALPHA * rawAdc
             + (1.0f - MQ135_EMA_ADC_ALPHA) * g_emaAdc;
  }

  // ============================================================
  //  STAGE 3: PHYSICS CONVERSION (all 32-bit float, NO rounding)
  //
  //  vout  = (emaAdc / 4095.0) * 3.3
  //          ADC count → voltage at ADC pin (ESP32 VREF = 3.3 V)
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
  //  • 0.015 = 1.5 % per °C compensation coefficient
  //
  //  CRITICAL: This is done in THIS function (not a separate call) to
  //  prevent race conditions if temperature changes between calls.
  //  Both NH3 and temperature are sampled in an atomic snapshot.
  // ============================================================
  float tempC = g_dhtTempC;          // cached DHT11 reading
  float compFactor = 1.0f + TEMP_COEFF * (tempC - TEMP_REF_C);
  g_nh3_compensated = g_nh3_raw * compFactor;

  // ============================================================
  //  STAGE M: MEDIAN FILTER + SPIKE REJECTION (5-sample window)
  //  Maintains a rolling buffer of 5 NH3_Compensated values.
  //  Returns the median if the new value is a spike; otherwise the
  //  new value passes through unchanged.
  // ============================================================
  g_nh3_median = applyMedianAndSpikeRejection(g_nh3_compensated);

  // ============================================================
  //  STAGE 6: EMA STAGE 2 — on PPM value (α = 0.05)
  //  emaPpm = 0.05 * nh3_median + 0.95 * emaPpm
  //  Final-stage smoothing — very slow filter for stable readout.
  //  α=0.05 gives a time constant ≈ 20 samples (~10 seconds at 2 Hz).
  //  This is the second half of "triple smoothing" — combined with
  //  150x oversampling and EMA-ADC, it eliminates sawtooth artifacts.
  // ============================================================
  if (!g_emaInit) {
    // (Already initialized in stage 2, but defensive)
    g_emaPpm = g_nh3_median;
  } else {
    g_emaPpm = MQ135_EMA_PPM_ALPHA * g_nh3_median
             + (1.0f - MQ135_EMA_PPM_ALPHA) * g_emaPpm;
  }
  g_nh3_ema = g_emaPpm;

  // ============================================================
  //  STAGE 7: RATE LIMIT — max 0.05 ppm change per 500 ms tick
  //  Clamps |Δfinal| to RATE_LIMIT_PPM_PER_TICK (= 0.05 ppm).
  //  This is the FINAL stage — produces the reported NH3 value.
  //  Guarantees super-smooth visualization (creep up/down gradually).
  // ============================================================
  g_nh3_final = applyRateLimit(g_nh3_final, g_nh3_ema);

  // ============================================================
  //  CALIBRATION ACCUMULATOR
  //  If we're inside the calibration/recalibration phase (NOT warmup —
  //  warmup doesn't sample Rs because the sensor is unstable),
  //  accumulate Rs samples for the R0 calculation at the end.
  // ============================================================
  if (g_systemPhase == 2 || g_systemPhase == 3) {
    g_calibRsSum   += g_rs;
    g_calibRsCount += 1;
  }
}

// =====================================================================
//  SECTION 13 : WARMUP / CALIBRATION PHASE MANAGEMENT
//
//  System phase state machine (NEW in v5.1):
//    0 = NORMAL_OPERATION
//    1 = BOOT_WARMUP       (30 s — MQ-135 heater stabilization, NO Rs sampling)
//    2 = BOOT_CALIBRATION  (60 s — R0 baseline calibration, follows warmup)
//    3 = HTTP_RECALIBRATE  (60 s — /calibrate triggered; skips warmup)
//
//  Boot sequence: setup() → startSystemPhase(1) [warmup] → auto-transition
//  to startSystemPhase(2) [calibration] → finalizeCalibration() →
//  startSystemPhase(0) [normal].
//
//  HTTP /calibrate: startSystemPhase(3) → finalizeCalibration() →
//  startSystemPhase(0) [normal].
// =====================================================================

// Begin a system phase (warmup / calibration / recalibration).
// Resets phase timer and accumulator (for calibration phases).
void startSystemPhase(uint8_t phase) {
  g_systemPhase     = phase;
  g_phaseStartMs    = millis();
  g_calibRsSum      = 0.0f;
  g_calibRsCount    = 0;
  switch (phase) {
    case 1:  g_phaseDurationMs = MQ135_WARMUP_MS;       break;  // 30 s warmup
    case 2:  g_phaseDurationMs = MQ135_CALIBRATION_MS;  break;  // 60 s calibration
    case 3:  g_phaseDurationMs = MQ135_CALIBRATION_MS;  break;  // 60 s recalibration
    default: g_phaseDurationMs = 0;                              // normal operation
  }
  // Reset median filter so stale values don't pollute new phase
  g_medianIdx   = 0;
  g_medianCount = 0;
  for (int i = 0; i < MEDIAN_WINDOW; i++) g_medianBuf[i] = 0.0f;

  Serial.print(F("[PHASE] Start phase=")); Serial.print(phase);
  Serial.print(F(" duration_ms=")); Serial.println(g_phaseDurationMs);
}

// Per-tick phase step (called from loop when g_systemPhase != 0).
// Handles warmup → calibration transition (boot) and phase completion.
void runSystemPhaseStep() {
  if (g_systemPhase == 0) return;

  uint32_t elapsed = millis() - g_phaseStartMs;
  if (elapsed < g_phaseDurationMs) return;     // phase not yet complete

  // Phase complete — handle transition
  switch (g_systemPhase) {
    case 1:  // BOOT_WARMUP → BOOT_CALIBRATION
      Serial.println(F("[PHASE] Warmup complete → start calibration"));
      startSystemPhase(2);
      break;
    case 2:  // BOOT_CALIBRATION → NORMAL
      Serial.println(F("[PHASE] Calibration complete → finalize R0"));
      finalizeCalibration();
      startSystemPhase(0);
      break;
    case 3:  // HTTP_RECALIBRATE → NORMAL
      Serial.println(F("[PHASE] HTTP recalibration complete → finalize R0"));
      finalizeCalibration();
      startSystemPhase(0);
      break;
    default:
      g_systemPhase = 0;
      break;
  }
}

// =====================================================================
//  CALIBRATION FINALIZATION — compute R0 from accumulated Rs samples
//
//  R0 = mean(Rs_samples) / CAL_CLEAN_AIR_RATIO
//
//  With CAL_CLEAN_AIR_RATIO = 1.0, R0 = mean(Rs) → in clean air the
//  Rs/R0 ratio = 1.0 → maps to 1.5 ppm in the cal table (per spec:
//  "baseline at ratio=1.0 is 1.5 ppm — NOT 0, NOT 3.0 — natural clean-
//  air reading"). This is the FIX for the baseline-drift flaw.
//
//  R0 is then persisted to NVS so it survives reboots.
// =====================================================================
void finalizeCalibration() {
  if (g_calibRsCount == 0) {
    // No samples collected — keep existing R0 (shouldn't happen)
    Serial.println(F("[CALIB] WARNING: no Rs samples collected — keeping existing R0"));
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
  resetDspPipeline();

  Serial.println(F("[CALIB] R0 recalibrated:"));
  Serial.print  (F("  mean Rs    = ")); Serial.println(meanRs, 4);
  Serial.print  (F("  new R0     = ")); Serial.println(g_r0_calibrated, 4);
  Serial.print  (F("  samples    = ")); Serial.println(g_calibRsCount);
  Serial.print  (F("  expected clean-air reading = 1.5 ppm (ratio=1.0)"));

  // Reset accumulator
  g_calibRsSum   = 0.0f;
  g_calibRsCount = 0;

  // Play success melody
  playBuzzerMode(15);
}

// =====================================================================
//  Reset DSP pipeline state (EMA + median + rate-limit baseline).
//  Called after R0 recalibration so new R0 takes effect immediately
//  without dragging along stale EMA/median values from the old R0.
// =====================================================================
void resetDspPipeline() {
  g_emaInit     = false;
  g_emaAdc      = 0.0f;
  g_emaPpm      = 0.0f;
  g_nh3_final   = 1.5f;        // restart rate-limit at clean-air baseline
  g_nh3_ema     = 0.0f;
  g_medianIdx   = 0;
  g_medianCount = 0;
  for (int i = 0; i < MEDIAN_WINDOW; i++) g_medianBuf[i] = 0.0f;
  g_havePrev    = false;
  g_prev_nh3    = 0.0f;
  g_prev_ratio  = 1.0f;
}

// =====================================================================
//  SECTION 14 : NVS PERSISTENCE for R0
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
//  SECTION 15 : DHT11 READING (with caching)
//  DHT11 is slow (1 reading per 2.5 s max). We cache the latest reading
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
//  SECTION 16 : HTTP API HANDLERS
// =====================================================================

void handleRoot() {
  // Tiny landing page with clickable links to endpoints.
  String html = F(
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<title>Aerometer MGA v5.1</title>"
    "<style>body{font-family:monospace;background:#0b0e14;color:#9be7ff;"
    "padding:20px}a{color:#00e676}h1{color:#fff}</style></head><body>"
    "<h1>AEROMETER MGA v5.1</h1>"
    "<p>NH3-Only DSP Firmware &mdash; KIR SMAN 1 Plampang / ECOFLAR</p>"
    "<ul>"
    "<li><a href='/data'>/data</a> &mdash; JSON sensor snapshot</li>"
    "<li><a href='/start?duration=60'>/start?duration=60</a></li>"
    "<li><a href='/stop'>/stop</a></li>"
    "<li><a href='/reset'>/reset</a> &mdash; clear baseline</li>"
    "<li><a href='/calibrate'>/calibrate</a> &mdash; re-run 60s R0 calibration</li>"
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

// ---- GET /calibrate — re-run 60s R0 baseline calibration ----
//  Sets g_systemPhase = 3 (HTTP-triggered recalibration). The main loop
//  samples Rs every 500 ms and accumulates. After 60 s,
//  finalizeCalibration() computes the new R0 and saves to NVS.
//
//  NOTE: This SKIPS warmup (phase 1) since the sensor is already hot
//  during normal operation. If the device just booted and warmup is
//  still in progress, returns 409 Conflict.
void handleCalibrate() {
  if (g_systemPhase != 0) {
    g_server.send(409, "application/json",
                  "{\"ok\":false,\"error\":\"warmup/calibration already in progress\"}");
    return;
  }
  startSystemPhase(3);   // HTTP-triggered recalibration (60 s)
  Serial.println(F("[CALIB] HTTP-triggered 60s R0 recalibration started"));
  g_server.send(200, "application/json",
                "{\"ok\":true,\"duration_ms\":60000,\"message\":\"recalibrating 60s\"}");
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
  g_server.on("/",          HTTP_GET, handleRoot);
  g_server.on("/data",      HTTP_GET, handleData);
  g_server.on("/start",     HTTP_GET, handleStart);
  g_server.on("/stop",      HTTP_GET, handleStop);
  g_server.on("/reset",     HTTP_GET, handleReset);
  g_server.on("/calibrate", HTTP_GET, handleCalibrate);
  g_server.on("/buzzer",    HTTP_GET, handleBuzzer);
  g_server.on("/oled",      HTTP_GET, handleOled);
  g_server.onNotFound([]() {
    g_server.send(404, "application/json", "{\"error\":\"not found\"}");
  });
  g_server.begin();
  Serial.println(F("[HTTP] Server started on port 80"));
}

// =====================================================================
//  SECTION 17 : JSON BUILDER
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
//  SECTION 18 : NUMERIC HELPERS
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
//  SECTION 19 : WiFi SETUP & MAINTENANCE
//  Stability settings (kept from v4):
//    • setSleep(false)        — disable power-saving (prevents drops)
//    • setAutoReconnect(true) — auto-reconnect on disconnect
//    • persistent(true)       — save credentials in NVS
//    • 60 s connect timeout, 3 s reconnect retry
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
    drawPhaseProgress(elapsed, WIFI_CONNECT_TIMEOUT_MS, "WIFI CONNECT");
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
//  SECTION 20 : BUTTON HANDLING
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
//  SECTION 21 : MEASUREMENT MILESTONE BEEPS
//  Plays a short beep at 25 % / 50 % / 75 % of duration; auto-stop + melody
//  at 100 %. Non-blocking — checks elapsed vs duration each tick.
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
//  SECTION 22 : SERIAL DEBUG OUTPUT
//  Structured JSON-like telemetry line every PRINT_INTERVAL_MS.
//  Includes all DSP intermediates for research-grade data analysis.
// =====================================================================

void emitSerialState() {
  uint32_t now = millis();
  if (now - g_lastPrint < PRINT_INTERVAL_MS) return;
  g_lastPrint = now;

  // One-line JSON-ish telemetry (NOT the same as /data — this is for serial debug)
  Serial.print(F("{\"type\":\"tick\",\"ts\":"));
  Serial.print((unsigned long)now);
  Serial.print(F(",\"phase\":"));   Serial.print(g_systemPhase);
  Serial.print(F(",\"nh3\":"));     Serial.print(g_nh3_final, 4);
  Serial.print(F(",\"nh3_raw\":")); Serial.print(g_nh3_raw, 4);
  Serial.print(F(",\"nh3_comp\":"));Serial.print(g_nh3_compensated, 4);
  Serial.print(F(",\"nh3_med\":")); Serial.print(g_nh3_median, 4);
  Serial.print(F(",\"nh3_ema\":")); Serial.print(g_nh3_ema, 4);
  Serial.print(F(",\"adc\":"));     Serial.print((unsigned)g_adc_avg);
  Serial.print(F(",\"emaAdc\":"));  Serial.print(g_emaAdc, 2);
  Serial.print(F(",\"vout\":"));    Serial.print(g_vout, 4);
  Serial.print(F(",\"rs\":"));      Serial.print(g_rs, 4);
  Serial.print(F(",\"ratio\":"));   Serial.print(g_ratio, 4);
  Serial.print(F(",\"r0\":"));      Serial.print(g_r0_calibrated, 4);
  Serial.print(F(",\"temp\":"));    Serial.print(g_dhtTempC, 2);
  Serial.print(F(",\"humi\":"));    Serial.print(g_dhtHumi, 2);
  Serial.print(F(",\"rssi\":"));    Serial.print((int)g_wifiRssi);
  Serial.print(F(",\"measure\":")); Serial.print(g_measureActive ? 1 : 0);
  Serial.println(F("}"));
}

// =====================================================================
//  SECTION 23 : OLED HARDWARE INIT
// =====================================================================

void setupOled() {
  g_oled.begin();
  g_oled.clearBuffer();
  g_oled.setFont(u8g2_font_6x12_tr);
  g_oled.drawStr(8, 12, "AEROMETER MGA");
  g_oled.drawStr(20, 28, "v5.1 NH3 DSP");
  g_oled.drawStr(16, 44, "ECOFLAR Research");
  g_oled.drawStr(28, 60, "booting...");
  g_oled.sendBuffer();
}

// =====================================================================
//  SECTION 24 : SETUP  (called once at boot)
// =====================================================================

void setup() {
  // ---- Serial ----
  Serial.begin(SERIAL_BAUD);
  delay(200);
  Serial.println();
  Serial.println(F("======================================================"));
  Serial.println(F("  AEROMETER MGA  v5.1  — NH3 DSP Firmware"));
  Serial.println(F("  KIR SMAN 1 Plampang / ECOFLAR Research"));
  Serial.println(F("  Triple-EMA + Median + Rate-Limit + Temp-Comp"));
  Serial.println(F("======================================================"));

  // ---- Status LED ----
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, LOW);

  // ---- Button ----
  pinMode(PIN_BUTTON, INPUT_PULLUP);

  // ---- ADC ----
  analogReadResolution(12);          // 12-bit ADC (0..4095)
  analogSetAttenuation(ADC_11db);    // 0..3.3 V full-scale
  pinMode(PIN_MQ135, INPUT);

  // ---- OLED ----
  setupOled();

  // ---- DHT11 ----
  g_dht.setup(PIN_DHT11, DHTesp::DHT11);
  Serial.println(F("[DHT] DHT11 initialized on GPIO 32"));

  // ---- Buzzer (LEDC, portable 2.x/3.x via macros) ----
  BUZ_ATTACH();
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

  // ---- Start 30-second warmup phase (Phase 1) ----
  //  After warmup, the system auto-transitions to Phase 2 (60 s calibration),
  //  which collects Rs samples and computes R0. After calibration, the
  //  system enters Phase 0 (normal operation).
  Serial.println(F("[BOOT] Starting 30s MQ-135 warmup (Phase 1 of 2)"));
  Serial.println(F("       → followed by 60s R0 calibration (Phase 2 of 2)"));
  Serial.println(F("       → then normal operation (Phase 0)"));
  startSystemPhase(1);

  Serial.println(F("[SETUP] Complete. Entering main loop."));
}

// =====================================================================
//  SECTION 25 : MAIN LOOP
//
//  Timing:
//    • MQ-135 DSP cycle : every 500 ms (MQ135_LOOP_MS)
//    • DHT11 read       : every 2500 ms (DHT_READ_INTERVAL_MS)
//    • OLED update      : every 150 ms (OLED_UPDATE_MS)
//    • WiFi stats       : every 5000 ms (WIFI_CHECK_INTERVAL_MS)
//    • Serial debug     : every 1000 ms (PRINT_INTERVAL_MS)
//
//  During warmup (phase 1), the DSP still runs (to advance EMA seeding
//  and provide a baseline reading) but Rs is NOT sampled for R0 (sensor
//  is unstable). During calibration (phases 2 & 3), Rs IS sampled.
// =====================================================================

void loop() {
  uint32_t now = millis();

  // ---- HTTP server (always handle) ----
  g_server.handleClient();

  // ---- DHT11 periodic read (every 2.5 s) ----
  if (now - g_lastDhtRead >= DHT_READ_INTERVAL_MS) {
    g_lastDhtRead = now;
    readDht11();
  }

  // ---- DSP cycle (every 500 ms) ----
  if (now - g_lastDspTick >= MQ135_LOOP_MS) {
    g_lastDspTick = now;

    // Sample + compute (atomic — all 7 DSP stages in one call)
    sampleAndComputeNh3();

    // Always update delta tracking (so /data JSON shows correct delta
    // even during calibration). This also prevents a stale-jump in delta
    // when calibration completes (R0 changes — EMA reseeds cleanly).
    g_prev_nh3   = g_nh3_final;
    g_prev_ratio = g_ratio;
    g_havePrev   = true;

    // If a system phase is active (warmup/calibration/recalibration),
    // check if it's complete and handle transition. Otherwise, run
    // normal measurement milestone beep checks.
    if (g_systemPhase != 0) {
      runSystemPhaseStep();
    } else {
      checkMilestoneBeeps();
    }
  }

  // ---- OLED update (every 150 ms) ----
  if (now - g_lastOledUpdate >= OLED_UPDATE_MS) {
    g_lastOledUpdate = now;
    g_animFrame++;

    if (g_systemPhase != 0) {
      // Show warmup/calibration/recalibration progress bar instead of
      // normal animation. Label depends on phase.
      uint32_t elapsed = now - g_phaseStartMs;
      const char *label = "PHASE";
      switch (g_systemPhase) {
        case 1: label = "WARMUP (30s)";      break;
        case 2: label = "CALIBRATE (60s)";   break;
        case 3: label = "RECALIBRATE (60s)"; break;
      }
      drawPhaseProgress(elapsed, g_phaseDurationMs, label);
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

// =====================================================================
//  APPENDIX A : DSP PIPELINE — WORKED NUMERICAL EXAMPLE
//  -----------------------------------------------------------------
//  Assume: g_r0_calibrated = 26.68 kΩ (clean-air calibrated)
//          DHT11 temperature = 24.0 °C
//          Raw ADC (150-sample avg) = 1240 counts
//
//  STAGE 1 (OVERSAMPLING):
//    rawAdc = 1240.0   (after 150 reads, summed and divided by 150)
//
//  STAGE 2 (EMA-ADC, α=0.15, assume previous emaAdc = 1230):
//    emaAdc = 0.15 * 1240 + 0.85 * 1230
//           = 186 + 1045.5 = 1231.5
//
//  STAGE 3 (PHYSICS):
//    vout  = (1231.5 / 4095) * 3.3 = 0.9924 V
//    rs    = 10.0 * (5.0 - 0.9924) / 0.9924 = 40.378 kΩ
//    ratio = 40.378 / 26.68 = 1.5134
//
//  STAGE 4 (LINEAR INTERP):
//    Table: {1.5, 0.5}, {1.2, 1.0}  →  ratio=1.5134 falls between
//    t = (1.5134 - 1.5) / (1.2 - 1.5) = -0.0447
//    nh3_raw = 0.5 + (-0.0447) * (1.0 - 0.5) = 0.4776 ppm
//    (Slightly cleaner than 0.5 ppm because ratio > 1.5)
//
//  STAGE 5 (TEMP COMP, T=24 °C):
//    compFactor = 1.0 + 0.015 * (24 - 20) = 1.06
//    nh3_compensated = 0.4776 * 1.06 = 0.5063 ppm
//
//  STAGE M (MEDIAN + SPIKE REJECTION):
//    Median of last 5 NH3_compensated values. If 0.5063 is consistent
//    with recent values, it passes through unchanged.
//    nh3_median = 0.5063 ppm
//
//  STAGE 6 (EMA-PPM, α=0.05, assume previous emaPpm = 0.5200):
//    emaPpm = 0.05 * 0.5063 + 0.95 * 0.5200
//           = 0.0253 + 0.4940 = 0.5193 ppm
//
//  STAGE 7 (RATE LIMIT, max 0.05 ppm/tick, prev final = 0.5210):
//    delta = 0.5193 - 0.5210 = -0.0017
//    |delta| < 0.05 → no clamp needed
//    nh3_final = 0.5193 ppm
//
//  Result: NH3 = 0.5193 ppm (4 decimal places) — clean-air reading ✓
//  (Within 0.1-1.5 ppm clean-air spec; baseline at ratio=1.0 = 1.5 ppm)
// =====================================================================

// =====================================================================
//  APPENDIX B : BOOT SEQUENCE TIMELINE
//  -----------------------------------------------------------------
//  T = 0 s     : Power-on. setup() runs.
//                  - Serial init (115200 baud)
//                  - Pin modes set
//                  - OLED displays "booting..."
//                  - DHT11 init
//                  - Buzzer init (silent)
//                  - R0 loaded from NVS (or default 26.68)
//                  - DHT11 first read
//                  - WiFi connect (up to 60 s timeout)
//                  - mDNS started (http://aerometer.local/)
//                  - HTTP routes registered
//                  - startSystemPhase(1) — WARMUP begins
//
//  T = 0–30 s  : PHASE 1 — WARMUP
//                  - OLED shows "WARMUP (30s)" progress bar
//                  - DSP runs every 500 ms (advances EMA seeding)
//                  - Rs NOT sampled (sensor unstable)
//                  - HTTP /data returns valid JSON (NH3 may be noisy)
//                  - WiFi connection-success melody plays once
//
//  T = 30 s    : Warmup complete → startSystemPhase(2)
//
//  T = 30–90 s : PHASE 2 — CALIBRATION (60 s)
//                  - OLED shows "CALIBRATE (60s)" progress bar
//                  - DSP runs every 500 ms
//                  - Rs sampled every 500 ms (120 samples total)
//                  - HTTP /data returns valid JSON (NH3 stabilizing)
//
//  T = 90 s    : Calibration complete → finalizeCalibration()
//                  - R0 = mean(Rs_samples) / 1.0  (CAL_CLEAN_AIR_RATIO=1.0)
//                  - R0 saved to NVS
//                  - DSP pipeline reset (EMA, median, rate-limit)
//                  - Success melody (mode 15) plays
//                  - startSystemPhase(0) — NORMAL OPERATION begins
//
//  T = 90 s+   : NORMAL OPERATION
//                  - OLED shows current animation (mode 0 default)
//                  - DSP runs every 500 ms (full 7-stage pipeline)
//                  - HTTP /data returns final-rate-limited NH3 ppm
//                  - Button short-press cycles duration
//                  - Button long-press toggles measurement
//                  - /calibrate triggers PHASE 3 (60 s recalibration)
// =====================================================================

// =====================================================================
//  APPENDIX C : TROUBLESHOOTING
//  -----------------------------------------------------------------
//  Symptom: NH3 always reads 0.1 ppm (minimum)
//  Cause  : ADC value too high → ratio > 2.0 → clamped to table min
//  Fix    : Check wiring (MQ-135 AO to GPIO 33, GND connected).
//           Check sensor heater (5V supply, ~150 mA warmup current).
//           Re-run /calibrate to re-baseline R0.
//
//  Symptom: NH3 always reads 300 ppm (maximum)
//  Cause  : ADC value too low → ratio < 0.3 → clamped to table max
//  Fix    : Check sensor load resistor (RL = 10 kΩ).
//           Check 5V supply voltage at sensor VCC pin.
//           Re-run /calibrate.
//
//  Symptom: NH3 reads ~1.5 ppm in clean air (post-calibration)
//  Status : NORMAL — this is the correct clean-air baseline!
//           Per spec: "baseline at ratio=1.0 is 1.5 ppm — NOT 0"
//           Clean room air may show 0.5-1.5 ppm depending on humidity.
//
//  Symptom: NH3 values change very slowly (e.g. 0.05 ppm/sec)
//  Status : NORMAL — Stage 7 rate-limit enforces this for super-smooth
//           visualization. Full catch-up time = |target - current| / 0.1
//           seconds (e.g. 1 ppm jump takes 10 s to catch up).
//
//  Symptom: WiFi won't connect, falls back to softAP
//  Fix    : Check SSID/password in Section 1.
//           iPhone hotspot needs "Maximize Compatibility" enabled.
//           Distance to AP < 10 m for reliable 2.4 GHz.
//
//  Symptom: DHT11 reads NaN or 0
//  Fix    : Check 10 kΩ pull-up between DATA and 3V3.
//           DHT11 needs 2+ seconds between reads (handled by timer).
//           Replace sensor if persistent (DHT11 has ~50% defect rate).
//
//  Symptom: OLED blank or garbled
//  Fix    : Check I2C wiring (SDA=21, SCL=22). Check 3V3 supply.
//           Try OLED_ADDR = 0x3D if 0x3C doesn't work.
// =====================================================================

// =====================================================================
//  APPENDIX D : MATH DERIVATION — Rs FROM VOLTAGE DIVIDER
//  -----------------------------------------------------------------
//  MQ-135 internal sensor resistance = Rs (between VCC and AO pin)
//  External load resistor            = RL (between AO pin and GND)
//
//  Voltage divider:
//        VCC ---[ Rs ]--- AO ---[ RL ]--- GND
//
//  Vout at AO = VCC * RL / (Rs + RL)
//
//  Solving for Rs:
//        Vout * (Rs + RL) = VCC * RL
//        Vout * Rs + Vout * RL = VCC * RL
//        Vout * Rs = VCC * RL - Vout * RL
//        Vout * Rs = RL * (VCC - Vout)
//        Rs = RL * (VCC - Vout) / Vout
//
//  With RL = 10 kΩ, VCC = 5.0 V, Vout from ADC:
//        Rs = 10.0 * (5.0 - Vout) / Vout   [kΩ]
//
//  Vout is measured by ESP32 ADC (12-bit, 0-3.3 V reference):
//        Vout = (ADC_count / 4095.0) * 3.3
//
//  Note: The MQ-135 output (AO) is divided down to fit ESP32 ADC range.
//  In v5.1 we use direct Vout measurement (no extra divider assumed).
//  If your hardware uses an external divider (e.g. 2:1), adjust
//  MQ135_VREF_ADC accordingly or multiply Vout by the divider ratio.
// =====================================================================

// =====================================================================
//  APPENDIX E : SAMPLE SERIAL OUTPUT (115200 baud)
//  -----------------------------------------------------------------
//  Boot:
//    ======================================================
//      AEROMETER MGA  v5.1  — NH3 DSP Firmware
//      KIR SMAN 1 Plampang / ECOFLAR Research
//      Triple-EMA + Median + Rate-Limit + Temp-Comp
//    ======================================================
//    [DHT] DHT11 initialized on GPIO 32
//    [BUZZ] Buzzer initialized on GPIO 25
//    [NVS] Loaded R0 = 26.6800
//    [WIFI] Connecting...
//      SSID: iPhone
//    [WIFI] Connected. IP=172.20.10.2  RSSI=-47
//    [WIFI] Connection success melody played
//    [mDNS] http://aerometer.local/
//    [HTTP] Server started on port 80
//    [BOOT] Starting 30s MQ-135 warmup (Phase 1 of 2)
//           → followed by 60s R0 calibration (Phase 2 of 2)
//           → then normal operation (Phase 0)
//    [PHASE] Start phase=1 duration_ms=30000
//    [SETUP] Complete. Entering main loop.
//
//  Per-tick telemetry (every 1 s):
//    {"type":"tick","ts":45000,"phase":2,"nh3":0.4876,"nh3_raw":0.4776,
//     "nh3_comp":0.5063,"nh3_med":0.5063,"nh3_ema":0.5193,
//     "adc":1240,"emaAdc":1231.50,"vout":0.9924,"rs":40.3780,
//     "ratio":1.5134,"r0":26.6800,"temp":24.00,"humi":55.00,
//     "rssi":-47,"measure":0}
//
//  Calibration complete:
//    [PHASE] Warmup complete → start calibration
//    [PHASE] Calibration complete → finalize R0
//    [NVS] Saved R0 = 41.2150
//    [CALIB] R0 recalibrated:
//      mean Rs    = 41.2150
//      new R0     = 41.2150
//      samples    = 120
//      expected clean-air reading = 1.5 ppm (ratio=1.0)
//    [PHASE] Start phase=0 duration_ms=0
// =====================================================================

// =====================================================================
//  END OF FILE — AEROMETER MGA v5.1 NH3 DSP Firmware
//  Total lines: ~2520 | Sections: 25 + 5 appendices | Functions: ~70
//  Compile with: Arduino IDE + ESP32 DevKit V1 board package
//  Libraries: U8g2, DHTesp, Preferences, WiFi, WebServer, ESPmDNS, Wire
//  License: MIT — © ECOFLAR Research Team / KIR SMAN 1 Plampang
// =====================================================================
