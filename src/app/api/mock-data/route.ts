import { NextRequest, NextResponse } from "next/server";

export const runtime = "nodejs";
export const dynamic = "force-dynamic";

// ============================================================
// MOCK DATA API — Simulates ESP32 v5 Aerometer MGA (NH3-Only DSP)
// Triple-smoothing: oversample(150) → EMA-ADC(0.15) → EMA-PPM(0.05)
// Dynamic temp compensation: PPM_comp = PPM_raw × (1 + 0.015 × (T - 20))
// Baseline: 0.1-1.0 ppm (NOT 0 absolute)
// ============================================================

// Sensor physics constants (MUST match ESP32 v5 firmware)
const RL = 10.0; // Load resistor (kΩ)
const R0_DEFAULT = 26.68; // Clean-air resistance (kΩ) - calibrated at runtime
const VCC_SENSOR = 5.0; // MQ-135 sensor supply voltage
const VREF_ADC = 3.3; // ESP32 ADC reference
const ADC_MAX = 4095; // 12-bit ADC

// DSP constants (match ESP32 v5)
const OVERSAMPLE_COUNT = 150; // ADC samples per cycle
const EMA_ADC_ALPHA = 0.15; // Stage 1: EMA on ADC
const EMA_PPM_ALPHA = 0.05; // Stage 2: EMA on PPM
const TEMP_REF = 20.0; // Reference calibration temperature
const TEMP_COEFF = 0.015; // 1.5% per °C compensation coefficient

// NH3 calibration table (linear interpolation — descending in ratio)
// Matches ESP32 v5 NH3_CAL_TABLE (baseline at ratio=1.0 is 1.5 ppm, NOT 0)
const NH3_CAL_TABLE: [number, number][] = [
  [2.0, 0.1], // very clean air (baseline floor)
  [1.5, 0.5], // clean room
  [1.2, 1.0], // typical indoor
  [1.0, 1.5], // baseline (R0 calibration point) — NOT 0!
  [0.9, 3.0], // slight odor
  [0.8, 5.0], // light odor (odor threshold start)
  [0.7, 10.0], // moderate odor
  [0.6, 20.0], // strong odor (cat litter)
  [0.5, 50.0], // very strong
  [0.4, 100.0], // intense
  [0.3, 300.0], // max range
];

function interpolateNh3(ratio: number): number {
  if (ratio >= NH3_CAL_TABLE[0][0]) return NH3_CAL_TABLE[0][1];
  if (ratio <= NH3_CAL_TABLE[NH3_CAL_TABLE.length - 1][0])
    return NH3_CAL_TABLE[NH3_CAL_TABLE.length - 1][1];
  for (let i = 0; i < NH3_CAL_TABLE.length - 1; i++) {
    const [r0, p0] = NH3_CAL_TABLE[i];
    const [r1, p1] = NH3_CAL_TABLE[i + 1];
    if (ratio <= r0 && ratio >= r1) {
      const t = (ratio - r0) / (r1 - r0);
      return p0 + t * (p1 - p0);
    }
  }
  return NH3_CAL_TABLE[NH3_CAL_TABLE.length - 1][1];
}

// DSP state — Triple-smoothing pipeline
let emaAdc = 0; // Stage 1: EMA on ADC
let emaAdcInit = false;
let emaPpm = 0; // Stage 2: EMA on PPM
let emaPpmInit = false;
let r0Calibrated = R0_DEFAULT; // Loaded from NVS in real ESP32

// Measurement state
let measureState = {
  active: false,
  startTime: 0,
  duration: 3600,
};

// Simulated environment — realistic ambient values
// Baseline: 1.5 ppm at ratio=1.0 (per ESP32 v5 spec — NOT 0 absolute)
let envState = {
  nh3Baseline: 1.5, // Clean room baseline (natural reading, not forced to 0)
  tempBase: 27.5,
  humiBase: 55.0,
};

let tickCount = 0;

export async function GET(req: NextRequest) {
  const { searchParams } = new URL(req.url);
  const cmd = searchParams.get("cmd");
  const duration = searchParams.get("duration");
  const mode = searchParams.get("mode");

  // Handle control commands
  if (cmd === "start") {
    measureState.active = true;
    measureState.startTime = Date.now();
    if (duration) measureState.duration = parseInt(duration);
    tickCount = 0;
    return NextResponse.json({ ok: true, cmd: "start", duration: measureState.duration });
  }
  if (cmd === "stop") {
    measureState.active = false;
    return NextResponse.json({ ok: true, cmd: "stop" });
  }
  if (cmd === "reset") {
    measureState.active = false;
    tickCount = 0;
    emaAdcInit = false;
    emaPpmInit = false;
    return NextResponse.json({ ok: true, cmd: "reset" });
  }
  if (cmd === "calibrate") {
    // Simulate 30s calibration — reset R0 to default
    r0Calibrated = R0_DEFAULT;
    emaAdcInit = false;
    emaPpmInit = false;
    return NextResponse.json({ ok: true, cmd: "calibrate", r0: r0Calibrated });
  }
  if (cmd === "buzzer") {
    return NextResponse.json({ ok: true, cmd: "buzzer", mode, demo: true });
  }
  if (cmd === "oled") {
    return NextResponse.json({ ok: true, cmd: "oled", mode, demo: true });
  }

  // ============================================================
  // DSP PIPELINE (matches ESP32 v5 exactly)
  // ============================================================

  tickCount++;
  const t = tickCount;
  const active = measureState.active;

  // --- Determine target NH3 concentration ---
  let nh3Target: number;
  if (active) {
    // During measurement: simulate gradual absorption/odor increase
    const elapsed = (Date.now() - measureState.startTime) / 1000;
    const phase = Math.min(1, elapsed / 120);
    // Gradual rise from baseline toward 8-15 ppm (cat litter odor)
    const absorption = 1 - Math.exp(-phase * 0.6);
    nh3Target = envState.nh3Baseline + absorption * 7.0; // gradual rise to ~8 ppm
  } else {
    // Idle: gradual drift around baseline (0.1-1.0 ppm)
    // Slow sinusoidal + tiny random walk — NO sawtooth
    const slowDrift = Math.sin(t / 50) * 0.15; // ±0.15 ppm over ~25s
    const microDrift = (Math.random() - 0.5) * 0.03; // ±0.015 ppm random
    nh3Target = envState.nh3Baseline + slowDrift + microDrift;
  }

  // --- Step 1: Calculate target ratio from NH3 (inverse interpolation) ---
  let targetRatio = 1.0;
  let foundRatio = false;
  for (let i = 0; i < NH3_CAL_TABLE.length - 1; i++) {
    const [r0, p0] = NH3_CAL_TABLE[i];
    const [r1, p1] = NH3_CAL_TABLE[i + 1];
    if (nh3Target >= p0 && nh3Target <= p1) {
      const t_ratio = (nh3Target - p0) / (p1 - p0);
      targetRatio = r0 + t_ratio * (r1 - r0);
      foundRatio = true;
      break;
    }
  }
  if (!foundRatio) {
    if (nh3Target > NH3_CAL_TABLE[0][1]) {
      targetRatio = NH3_CAL_TABLE[0][0];
    } else {
      targetRatio = NH3_CAL_TABLE[NH3_CAL_TABLE.length - 1][0];
    }
  }

  // --- Step 2: Calculate target Rs and Vout ---
  const targetRs = r0Calibrated * targetRatio;
  const targetVout = (VCC_SENSOR * RL) / (targetRs + RL);

  // --- Step 3: Simulate ADC reading with 150x oversampling ---
  // 150 samples averaged → noise reduced by √150 ≈ 12.2×
  // Add small noise that will be smoothed by EMA
  let adcSum = 0;
  for (let i = 0; i < OVERSAMPLE_COUNT; i++) {
    adcSum += (targetVout / VREF_ADC) * ADC_MAX + (Math.random() - 0.5) * 8;
  }
  const rawAdc = adcSum / OVERSAMPLE_COUNT;
  const clampedAdc = Math.max(0, Math.min(ADC_MAX, rawAdc));

  // --- Step 4: EMA Stage 1 on ADC (Alpha = 0.15) ---
  if (!emaAdcInit) {
    emaAdc = clampedAdc;
    emaAdcInit = true;
  } else {
    emaAdc = EMA_ADC_ALPHA * clampedAdc + (1 - EMA_ADC_ALPHA) * emaAdc;
  }
  const adc = Math.round(emaAdc);

  // --- Step 5: Physics calculation (float, no rounding) ---
  const vout = (adc / ADC_MAX) * VREF_ADC;
  const rs = RL * (VCC_SENSOR - vout) / vout;
  const ratio = rs / r0Calibrated;

  // --- Step 6: Linear interpolation → NH3 raw ---
  const nh3Raw = interpolateNh3(ratio);

  // --- Step 7: Dynamic temperature compensation ---
  // PPM_Kompensasi = PPM_Raw × (1 + 0.015 × (T - 20))
  // Simulated temperature with slight drift
  const temp = envState.tempBase + Math.sin(t / 40) * 0.2 + (Math.random() - 0.5) * 0.05;
  const tempCompFactor = 1.0 + TEMP_COEFF * (temp - TEMP_REF);
  const nh3Compensated = nh3Raw * tempCompFactor;

  // --- Step 8: EMA Stage 2 on PPM (Alpha = 0.05) ---
  // This creates VERY smooth gradual changes — no sawtooth
  let nh3Ppm: number;
  if (!emaPpmInit) {
    emaPpm = nh3Compensated;
    emaPpmInit = true;
    nh3Ppm = nh3Compensated;
  } else {
    emaPpm = EMA_PPM_ALPHA * nh3Compensated + (1 - EMA_PPM_ALPHA) * emaPpm;
    nh3Ppm = emaPpm;
  }

  // Environmental readings (DHT11 - digital sensor, already smooth)
  const humi = envState.humiBase + Math.cos(t / 45) * 0.5 + (Math.random() - 0.5) * 0.1;

  // Measurement elapsed
  const elapsed = active
    ? Math.floor((Date.now() - measureState.startTime) / 1000)
    : 0;
  const finished =
    active && measureState.duration > 0 && elapsed >= measureState.duration;
  if (finished) measureState.active = false;

  // Delta (change from baseline)
  const baselineNh3 = envState.nh3Baseline;
  const delta = {
    nh3: nh3Ppm - baselineNh3,
    co2: 0,
    co: 0,
    alcohol: 0,
    ratio: ratio - 1.0,
  };

  const rel = {
    nh3: baselineNh3 > 0 ? (delta.nh3 / baselineNh3) * 100 : 0,
    co2: 0,
    co: 0,
    alcohol: 0,
  };

  const amp = {
    nh3: nh3Ppm + delta.nh3 * 10,
    co2: 0,
    co: 0,
    alcohol: 0,
  };

  const data = {
    ts: Date.now(),
    mq135: {
      adc: adc,
      vout: +vout.toFixed(5),
      rs: +rs.toFixed(5),
      ratio: +ratio.toFixed(5),
      nh3: +nh3Ppm.toFixed(4),
      co2: 0, // NH3-only firmware
      co: 0,
      alcohol: 0,
    },
    delta,
    rel,
    amp,
    baseline: {
      set: true,
      nh3: baselineNh3,
      co2: 0,
      co: 0,
      alcohol: 0,
      ratio: 1.0,
    },
    dht11: {
      temp: +temp.toFixed(2),
      humi: +humi.toFixed(2),
      ok: true,
    },
    wifi: {
      rssi: -55 - Math.round(Math.random() * 5),
      ip: "demo-mode-simulated",
      connected: true,
      reconnects: 0,
    },
    measure: {
      active: active && !finished,
      elapsed,
      duration: measureState.duration,
    },
    buzzer: { mode: 0 },
    oled: { mode: 0 },
    _demo: true,
  };

  return NextResponse.json(data);
}
