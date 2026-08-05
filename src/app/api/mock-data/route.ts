import { NextRequest, NextResponse } from "next/server";

export const runtime = "nodejs";
export const dynamic = "force-dynamic";

// In-memory measurement state (simulates ESP32)
let measureState = {
  active: false,
  startTime: 0,
  duration: 3600,
};

// Simulated baseline values (with drift to mimic real sensor behavior)
let baseline = {
  nh3: 8.5,
  co2: 650,
  co: 1.2,
  alcohol: 0.8,
  temp: 27.5,
  humi: 55.0,
  ratio: 0.42,
  adc: 1850,
};

let tickCount = 0;

export async function GET(req: NextRequest) {
  const { searchParams } = new URL(req.url);
  const cmd = searchParams.get("cmd"); // start, stop, reset, buzzer, oled
  const duration = searchParams.get("duration");
  const mode = searchParams.get("mode");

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
    baseline = {
      nh3: 8.5,
      co2: 650,
      co: 1.2,
      alcohol: 0.8,
      temp: 27.5,
      humi: 55.0,
      ratio: 0.42,
      adc: 1850,
    };
    return NextResponse.json({ ok: true, cmd: "reset" });
  }
  if (cmd === "buzzer") {
    return NextResponse.json({ ok: true, cmd: "buzzer", mode });
  }
  if (cmd === "oled") {
    return NextResponse.json({ ok: true, cmd: "oled", mode });
  }

  // Generate sensor data
  tickCount++;
  const t = tickCount;
  const active = measureState.active;

  // Simulate gas absorption dynamics (ECOFLAR: NH3 decreases over time when absorbing)
  let nh3, co2, co, alcohol, temp, humi, ratio, adc, vout, rs;

  if (active) {
    // During measurement: simulate absorption curve with noise
    const phase = Math.min(1, t / 60); // 0 to 1 over ~30s
    const absorption = 1 - Math.exp(-phase * 2); // exponential approach
    nh3 = baseline.nh3 * (1 - absorption * 0.6) + (Math.random() - 0.5) * 0.8;
    co2 = baseline.co2 * (1 - absorption * 0.3) + (Math.random() - 0.5) * 20;
    co = baseline.co + (Math.random() - 0.5) * 0.3 + Math.sin(t / 5) * 0.2;
    alcohol = baseline.alcohol * (1 - absorption * 0.4) + (Math.random() - 0.5) * 0.1;
    temp = baseline.temp + Math.sin(t / 10) * 0.5 + (Math.random() - 0.5) * 0.2;
    humi = baseline.humi - absorption * 3 + Math.sin(t / 8) * 1 + (Math.random() - 0.5) * 0.5;
    ratio = baseline.ratio + (Math.random() - 0.5) * 0.02 + absorption * 0.05;
    adc = baseline.adc + Math.round((Math.random() - 0.5) * 30) + Math.round(absorption * 50);
  } else {
    // Idle: small fluctuations
    nh3 = baseline.nh3 + (Math.random() - 0.5) * 0.3;
    co2 = baseline.co2 + (Math.random() - 0.5) * 10;
    co = baseline.co + (Math.random() - 0.5) * 0.1;
    alcohol = baseline.alcohol + (Math.random() - 0.5) * 0.05;
    temp = baseline.temp + (Math.random() - 0.5) * 0.3;
    humi = baseline.humi + (Math.random() - 0.5) * 0.8;
    ratio = baseline.ratio + (Math.random() - 0.5) * 0.01;
    adc = baseline.adc + Math.round((Math.random() - 0.5) * 20);
  }

  vout = (adc / 4095) * 3.3;
  rs = (3.3 - vout) / vout * 10; // simplified Rs in kOhm

  const elapsed = active ? Math.floor((Date.now() - measureState.startTime) / 1000) : 0;
  const finished = active && measureState.duration > 0 && elapsed >= measureState.duration;
  if (finished) {
    measureState.active = false;
  }

  // Delta (vs previous tick) - simulated
  const delta = {
    nh3: active ? (Math.random() - 0.55) * 0.5 : (Math.random() - 0.5) * 0.1,
    co2: active ? (Math.random() - 0.55) * 8 : (Math.random() - 0.5) * 3,
    co: active ? (Math.random() - 0.5) * 0.2 : (Math.random() - 0.5) * 0.05,
    alcohol: active ? (Math.random() - 0.5) * 0.08 : (Math.random() - 0.5) * 0.03,
  };

  const data = {
    mq135: {
      nh3: Math.max(0, nh3),
      co2: Math.max(0, co2),
      co: Math.max(0, co),
      alcohol: Math.max(0, alcohol),
      ratio: Math.max(0.01, ratio),
      adc: Math.max(0, adc),
      vout: Math.max(0, vout),
      rs: Math.max(0.01, rs),
    },
    dht11: {
      temp: Math.max(0, temp),
      humi: Math.max(0, Math.min(100, humi)),
    },
    delta,
    measure: {
      active: active && !finished,
      elapsed,
      duration: measureState.duration,
    },
    ts: Date.now(),
  };

  return NextResponse.json(data);
}
