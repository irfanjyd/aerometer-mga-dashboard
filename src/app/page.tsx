"use client";

import { useEffect, useRef, useState, useCallback } from "react";
import Chart from "chart.js/auto";
import {
  MeasurementSession,
  MeasurementData,
  GasKey,
  GasStats,
  GAS_CONFIG,
  GAS_KEYS,
  emptyStats,
  emptyMeasurementData,
} from "@/lib/aero-types";
import { updateStat, computeAllStats, badgeClass } from "@/lib/aero-stats";
import {
  generateSensorCSV,
  generateDebugCSV,
  downloadFile,
  downloadBlob,
} from "@/lib/aero-csv";
import {
  loadHistory,
  addSessionToHistory,
  generateSessionId,
} from "@/lib/aero-history";
import { lttbDownsample, emaSmooth, Point } from "@/lib/aero-chart";
import HistorySection from "@/components/HistorySection";

// Chart display: downsample to this many points for clear trend visibility
const CHART_DISPLAY_THRESHOLD = 280;
// Keep full log (no cap) - for CSV/PNG downloads we use ALL data points
const MAX_LOG_POINTS = 20000;

interface DisplayValues {
  nh3: number;
  co2: number;
  co: number;
  alcohol: number;
  temp: number;
  humi: number;
  dN: number;
  dC: number;
  vR: number;
}

export default function Home() {
  // ===== State =====
  const [titleSpans] = useState(() =>
    "AEROMETER MGA".split("").map((c, i) => ({ c, d: i * 0.12 }))
  );
  const [ecoOpen, setEcoOpen] = useState(false);
  const [demoMode, setDemoMode] = useState(true);
  const [smoothing, setSmoothing] = useState(true); // EMA smoothing toggle
  const [smoothingAlpha, setSmoothingAlpha] = useState(0.3);

  const [ipAddress, setIpAddress] = useState("172.20.10.2");
  const [duration, setDuration] = useState(3600);
  const [customDur, setCustomDur] = useState("");
  const [customUnit, setCustomUnit] = useState("60");

  const [gasVisible, setGasVisible] = useState({
    nh3: true,
    co2: false, // NH3-only firmware — CO2 always 0
    co: false, // disabled
    alcohol: false, // disabled
    temp: true,
    humi: true,
  });

  const [isMeasuring, setIsMeasuring] = useState(false);
  const [connected, setConnected] = useState(false);
  const [statusText, setStatusText] = useState("Disconnected");
  const [lastUpdate, setLastUpdate] = useState("");
  const [elapsed, setElapsed] = useState("00:00");
  const [values, setValues] = useState<DisplayValues>({
    nh3: 0,
    co2: 0,
    co: 0,
    alcohol: 0,
    temp: 0,
    humi: 0,
    dN: 0,
    dC: 0,
    vR: 0,
  });
  const [statsDisplay, setStatsDisplay] = useState<Record<GasKey, GasStats>>({
    nh3: emptyStats(),
    co2: emptyStats(),
    co: emptyStats(),
    alcohol: emptyStats(),
  });
  const [aiText, setAiText] = useState(
    "Waiting for measurement data..."
  );
  const [history, setHistory] = useState<MeasurementSession[]>([]);
  const [termLines, setTermLines] = useState<
    { html: string; key: number }[]
  >([{ html: '<span class="tm">[AEROMETER MGA] Debug terminal ready. Start measurement to see data...</span>', key: 0 }]);

  // ===== Refs (mutable, no re-render) =====
  const chartRef = useRef<Chart | null>(null);
  const chartCanvasRef = useRef<HTMLCanvasElement | null>(null);
  const measStartRef = useRef<number>(0);
  const dataLogRef = useRef<MeasurementData>(emptyMeasurementData());
  const debugLogRef = useRef<{ t: string; m: string }[]>([]);
  const statRef = useRef<Record<GasKey, GasStats>>({
    nh3: emptyStats(),
    co2: emptyStats(),
    co: emptyStats(),
    alcohol: emptyStats(),
  });
  const termKeyRef = useRef(0);
  const retryDelayRef = useRef(500);
  const tickRef = useRef(0);

  // ===== URL helpers =====
  // Use proxy API for real ESP32 to avoid CORS issues
  const dataUrl = useCallback(() => {
    if (demoMode) return "/api/mock-data";
    return `/api/esp32?ip=${encodeURIComponent(ipAddress.trim())}&path=/data`;
  }, [demoMode, ipAddress]);

  const ctlUrl = useCallback(
    (cmd: string, params?: Record<string, string | number>) => {
      const p = params
        ? "?" +
          Object.entries(params)
            .map(([k, v]) => `${k}=${v}`)
            .join("&")
        : "";
      if (demoMode) return `/api/mock-data?cmd=${cmd}${p ? "&" + p.slice(1) : ""}`;
      // Use proxy for real ESP32 (avoids CORS)
      return `/api/esp32?ip=${encodeURIComponent(ipAddress.trim())}&path=/${cmd}${p}`;
    },
    [demoMode, ipAddress]
  );

  // ===== Chart init =====
  useEffect(() => {
    if (!chartCanvasRef.current) return;
    const mkDataset = (
      label: string,
      color: string,
      hidden = false,
      yAxisID?: string
    ) => ({
      label,
      data: [] as (number | null)[],
      borderColor: color,
      backgroundColor: (context: { chart: Chart; type: string }) => {
        const chart = context.chart;
        const { ctx, chartArea } = chart;
        if (!chartArea) return color + "15";
        // Create gradient fill for cool visual effect
        const gradient = ctx.createLinearGradient(0, chartArea.top, 0, chartArea.bottom);
        gradient.addColorStop(0, color + "55");
        gradient.addColorStop(0.5, color + "22");
        gradient.addColorStop(1, color + "05");
        return gradient;
      },
      borderWidth: 2.5,
      pointRadius: 0,
      pointHoverRadius: 5,
      pointHoverBackgroundColor: color,
      pointHoverBorderColor: "#ffffff",
      pointHoverBorderWidth: 2,
      fill: true,
      tension: 0.4, // Smooth curved line (per megaprompt spec)
      hidden,
      yAxisID: yAxisID as string | undefined,
      // Shadow/glow effect for NH3 line
      ...(label === "NH₃" && {
        shadowColor: color,
        shadowBlur: 8,
      }),
    });

    const chart = new Chart(chartCanvasRef.current, {
      type: "line",
      data: {
        labels: [] as string[],
        datasets: [
          mkDataset("NH₃", "#00e676"),
          mkDataset("CO₂", "#448aff", true),
          mkDataset("CO", "#ffab00", true),
          mkDataset("Alcohol", "#18ffff", true),
          mkDataset("Temp (°C)", "#ff6d00", true, "y2"),
          mkDataset("RH (%)", "#aa00ff", true, "y2"),
        ],
      },
      options: {
        animation: {
          duration: 400, // Smooth transition animations
          easing: "easeInOutQuart",
        },
        // Cool interaction animations
        interactions: {
          intersect: false,
          mode: "index",
        },
        responsive: true,
        maintainAspectRatio: false,
        interaction: { mode: "index", intersect: false },
        scales: {
          x: {
            ticks: {
              color: "#555",
              font: { size: 8 },
              maxTicksLimit: 12,
            },
            grid: { color: "#1a1a3a" },
          },
          y: {
            position: "left",
            // ANTI-AUTO-SCALE: use suggestedMin/suggestedMax as hints
            // These are updated dynamically in rebuildChartFromLog
            suggestedMin: 0,
            suggestedMax: 10,
            ticks: { color: "#888", font: { size: 9 } },
            grid: { color: "#1a1a3a" },
            title: {
              display: true,
              text: "NH₃ (ppm)",
              color: "#00e676",
            },
          },
          y2: {
            position: "right",
            suggestedMin: 20,
            suggestedMax: 40,
            ticks: { color: "#888", font: { size: 9 } },
            grid: { drawOnChartArea: false },
            title: { display: true, text: "Temp °C / RH %", color: "#888" },
          },
        },
        plugins: {
          legend: {
            labels: {
              color: "#ccc",
              font: { size: 10 },
              usePointStyle: true,
              pointStyle: "circle",
            },
          },
          tooltip: {
            backgroundColor: "#0d1a35ee",
            titleColor: "#4fc3f7",
            bodyColor: "#ccc",
            borderColor: "#1d3557",
            borderWidth: 1,
            padding: 8,
            callbacks: {
              label: (c: { dataset: { label?: string }; parsed: { y: number | null } }) =>
                `${c.dataset.label}: ${c.parsed.y != null ? c.parsed.y.toFixed(4) : "—"}`,
            },
          },
        },
      },
    });
    chartRef.current = chart;
    return () => {
      chart.destroy();
      chartRef.current = null;
    };
  }, []);

  // ===== Update chart visibility =====
  useEffect(() => {
    const chart = chartRef.current;
    if (!chart) return;
    chart.data.datasets[0].hidden = !gasVisible.nh3;
    chart.data.datasets[1].hidden = !gasVisible.co2;
    chart.data.datasets[2].hidden = !gasVisible.co;
    chart.data.datasets[3].hidden = !gasVisible.alcohol;
    chart.data.datasets[4].hidden = !gasVisible.temp;
    chart.data.datasets[5].hidden = !gasVisible.humi;
    chart.update("none");
  }, [gasVisible]);

  // ===== Rebuild chart from full log with LTTB downsampling + smoothing =====
  // This ensures clear trend visibility even for 1-hour measurements
  // Full data is always preserved in dataLogRef for CSV/PNG downloads
  const rebuildChartFromLog = useCallback(() => {
    const chart = chartRef.current;
    if (!chart) return;
    const log = dataLogRef.current;
    const n = log.ts.length;
    if (n === 0) return;

    // Raw series
    const rawSeries = [
      { key: "nh3" as const, values: log.nh3, visible: gasVisible.nh3 },
      { key: "co2" as const, values: log.co2, visible: gasVisible.co2 },
      { key: "co" as const, values: log.co, visible: gasVisible.co },
      { key: "alcohol" as const, values: log.alcohol, visible: gasVisible.alcohol },
      { key: "temp" as const, values: log.temp, visible: gasVisible.temp },
      { key: "humi" as const, values: log.humi, visible: gasVisible.humi },
    ];

    // Apply EMA smoothing if enabled
    const processedSeries = rawSeries.map((s) => ({
      ...s,
      processed: smoothing ? emaSmooth(s.values, smoothingAlpha) : s.values,
    }));

    // Downsample timestamps using LTTB on the first visible series (or NH3 as fallback)
    let refSeries = processedSeries.find((s) => s.visible) || processedSeries[0];
    const refPoints: Point[] = refSeries.processed.map((v, i) => ({ x: i, y: v }));
    const sampled = lttbDownsample(refPoints, CHART_DISPLAY_THRESHOLD);
    const indices = sampled.map((p) => p.x);

    // Build labels (show elapsed time MM:SS or HH:MM:SS for long sessions)
    const newLabels: string[] = indices.map((i) => {
      const ts = new Date(log.ts[i]);
      if (n > 3600) {
        // Long session: show HH:MM:SS
        return ts.toLocaleTimeString("id-ID", {
          hour: "2-digit",
          minute: "2-digit",
          second: "2-digit",
        });
      }
      // Short session: show MM:SS elapsed
      const elapsed = Math.floor((ts.getTime() - new Date(log.ts[0]).getTime()) / 1000);
      const m = Math.floor(elapsed / 60);
      const s = elapsed % 60;
      return `${String(m).padStart(2, "0")}:${String(s).padStart(2, "0")}`;
    });

    chart.data.labels = newLabels;
    processedSeries.forEach((s, i) => {
      chart.data.datasets[i].data = indices.map((idx) => s.processed[idx] ?? null);
    });

    // ANTI-AUTO-SCALE (per megaprompt): enforce minimum ±5 ppm range on Y axis
    // Prevents extreme zoom on micro-fluctuations (0.01 ppm changes won't look like giant spikes)
    const nh3Values = processedSeries[0].processed.filter((v) => v != null && !isNaN(v));
    if (nh3Values.length > 0) {
      const dataMin = Math.min(...nh3Values);
      const dataMax = Math.max(...nh3Values);
      const dataRange = dataMax - dataMin;
      const yScale = chart.options.scales?.y as
        | { min?: number; max?: number; suggestedMin?: number; suggestedMax?: number }
        | undefined;
      if (yScale) {
        if (dataRange < 5) {
          // Enforce MINIMUM 5 ppm visible range centered on data
          const center = (dataMin + dataMax) / 2;
          // Use both min/max (hard limits) AND suggestedMin/suggestedMax
          yScale.min = Math.max(0, center - 2.5);
          yScale.max = center + 2.5;
          yScale.suggestedMin = Math.max(0, center - 2.5);
          yScale.suggestedMax = center + 2.5;
        } else {
          // Use data range with 15% padding
          const padding = dataRange * 0.15;
          yScale.min = Math.max(0, dataMin - padding);
          yScale.max = dataMax + padding;
          yScale.suggestedMin = Math.max(0, dataMin - padding);
          yScale.suggestedMax = dataMax + padding;
        }
      }
    }

    chart.update("none");
  }, [gasVisible, smoothing, smoothingAlpha]);

  // ===== Load history on mount =====
  useEffect(() => {
    setHistory(loadHistory());
  }, []);

  // ===== Rebuild chart when smoothing settings change =====
  useEffect(() => {
    rebuildChartFromLog();
  }, [smoothing, smoothingAlpha, rebuildChartFromLog]);

  // ===== Fetch loop — robust persistent connection =====
  // Uses a fixed interval with fast reconnect, never gives up
  useEffect(() => {
    let active = true;
    let timer: ReturnType<typeof setTimeout>;
    let consecutiveErrors = 0;

    async function fetchData() {
      if (!active) return;
      try {
        // Longer timeout (8s) for slow networks, but fast reconnect on success
        const controller = new AbortController();
        const to = setTimeout(() => controller.abort(), 8000);
        const res = await fetch(dataUrl(), {
          signal: controller.signal,
          // Disable cache to always get fresh data
          cache: "no-store",
          headers: { "Cache-Control": "no-cache" },
        });
        clearTimeout(to);
        if (!res.ok) throw new Error("HTTP " + res.status);
        const d = await res.json();

        // SUCCESS — reset error counter and retry delay
        consecutiveErrors = 0;
        retryDelayRef.current = 500; // Fast polling (500ms) when connected
        if (!connected) {
          setConnected(true);
          setStatusText("Connected");
        }
        setLastUpdate(new Date().toLocaleTimeString("id-ID"));

        const nh3 = d.mq135.nh3;
        const co2 = d.mq135.co2;
        const co = d.mq135.co;
        const alc = d.mq135.alcohol;
        const temp = d.dht11.temp;
        const humi = d.dht11.humi;
        const delta = d.delta || {};
        const ratio = d.mq135.ratio;
        const adc = d.mq135.adc;
        const vout = d.mq135.vout;
        const rs = d.mq135.rs;

        setValues({
          nh3,
          co2,
          co,
          alcohol: alc,
          temp,
          humi,
          dN: delta.nh3 || 0,
          dC: delta.co2 || 0,
          vR: ratio,
        });

        // Update chart - rebuild from full log with LTTB downsampling for clear trends
        rebuildChartFromLog();

        // Stats (only during measurement)
        if (isMeasuring) {
          statRef.current.nh3 = updateStat(statRef.current.nh3, nh3);
          statRef.current.co2 = updateStat(statRef.current.co2, co2);
          statRef.current.co = updateStat(statRef.current.co, co);
          statRef.current.alcohol = updateStat(statRef.current.alcohol, alc);
          setStatsDisplay({ ...statRef.current });
        }

        // Log data
        const ts = new Date().toISOString();
        const log = dataLogRef.current;
        log.ts.push(ts);
        log.nh3.push(nh3);
        log.co2.push(co2);
        log.co.push(co);
        log.alcohol.push(alc);
        log.temp.push(temp);
        log.humi.push(humi);
        log.adc.push(adc);
        log.vout.push(vout);
        log.rs.push(rs);
        log.ratio.push(ratio);
        log.dN.push(delta.nh3 || 0);
        log.dC.push(delta.co2 || 0);
        log.dCo.push(delta.co || 0);
        log.dA.push(delta.alcohol || 0);

        // Cap log size (keep recent data, preserve full resolution)
        if (log.ts.length > MAX_LOG_POINTS) {
          const cut = log.ts.length - MAX_LOG_POINTS;
          (Object.keys(log) as (keyof MeasurementData)[]).forEach((k) => {
            log[k] = log[k].slice(cut);
          });
        }

        // Debug terminal
        const now = new Date();
        const timeStr =
          now.toLocaleTimeString("id-ID", {
            hour: "2-digit",
            minute: "2-digit",
            second: "2-digit",
          }) +
          "." +
          String(now.getMilliseconds()).padStart(3, "0");
        const measActive = d.measure && d.measure.active;
        const dbgLine =
          `<span class="tm">${timeStr}</span> ` +
          `<span class="tk">N:</span><span class="tv">${nh3.toFixed(4)}</span> ` +
          `<span class="tk">C:</span><span class="tv">${co2.toFixed(1)}</span> ` +
          `<span class="tk">Co:</span><span class="tv">${co.toFixed(4)}</span> ` +
          `<span class="tk">A:</span><span class="tv">${alc.toFixed(4)}</span> ` +
          `<span class="tk">R:</span><span class="tv">${ratio.toFixed(5)}</span> ` +
          `<span class="ts">|T:</span><span class="tv">${temp.toFixed(1)}</span> ` +
          `<span class="ts">H:</span><span class="tv">${humi.toFixed(1)}</span> ` +
          `<span class="ts">|dN:</span><span class="tv">${(delta.nh3 || 0).toFixed(4)}</span> ` +
          `<span class="ts">|ADC:</span><span class="tv">${adc.toFixed(0)}</span> ` +
          `<span class="ts">|Vo:</span><span class="tv">${vout.toFixed(4)}V</span> ` +
          `<span class="ts">|Rs:</span><span class="tv">${rs.toFixed(4)}k</span> ` +
          `<span class="${measActive ? "te" : "tp"}">${measActive ? "MEAS" : "IDLE"}</span>`;
        const dbgPlain =
          `N:${nh3.toFixed(4)} C:${co2.toFixed(1)} Co:${co.toFixed(4)} A:${alc.toFixed(4)} R:${ratio.toFixed(5)}` +
          `|T:${temp.toFixed(1)} H:${humi.toFixed(1)}|dN:${(delta.nh3 || 0).toFixed(4)}` +
          `|ADC:${adc.toFixed(0)}|Vo:${vout.toFixed(4)}V|Rs:${rs.toFixed(4)}k|` +
          (measActive ? "MEAS" : "IDLE");
        debugLogRef.current.push({ t: timeStr, m: dbgPlain });
        if (debugLogRef.current.length > 2000) {
          debugLogRef.current = debugLogRef.current.slice(-2000);
        }
        termKeyRef.current += 1;
        setTermLines((prev) => {
          const next = [...prev, { html: dbgLine, key: termKeyRef.current }];
          if (next.length > 100) next.shift();
          return next;
        });

        // Auto-stop when measurement completes
        if (d.measure && !d.measure.active && isMeasuring) {
          handleStopAuto();
        }
      } catch (e) {
        consecutiveErrors++;
        // Only mark as disconnected after 3 consecutive errors (prevents flicker)
        if (consecutiveErrors >= 3) {
          setConnected(false);
          setStatusText(`Reconnecting... (${consecutiveErrors})`);
        }
        // Gentle backoff: 1s → 2s → 3s → max 5s (never give up)
        const backoff = Math.min(500 * Math.pow(1.5, consecutiveErrors), 5000);
        retryDelayRef.current = backoff;
      }
      // Always schedule next fetch — never stop trying
      timer = setTimeout(fetchData, Math.max(retryDelayRef.current, 500));
    }

    timer = setTimeout(fetchData, 300);
    return () => {
      active = false;
      clearTimeout(timer);
    };
  }, [dataUrl, isMeasuring, gasVisible, connected]);

  // ===== Timer update =====
  useEffect(() => {
    const iv = setInterval(() => {
      if (!isMeasuring) return;
      const el = Math.floor((Date.now() - measStartRef.current) / 1000);
      const m = Math.floor(el / 60);
      const s = el % 60;
      const tot =
        duration > 0
          ? "/" + Math.floor(duration / 60) + ":" + String(duration % 60).padStart(2, "0")
          : "/∞";
      setElapsed(String(m).padStart(2, "0") + ":" + String(s).padStart(2, "0") + tot);
    }, 200);
    return () => clearInterval(iv);
  }, [isMeasuring, duration]);

  // ===== Control handlers =====
  async function handleStart() {
    try {
      await fetch(ctlUrl("start", { duration }), {
        signal: AbortSignal.timeout(2000),
      });
    } catch {}
    // Reset logs and stats for new measurement
    dataLogRef.current = emptyMeasurementData();
    debugLogRef.current = [];
    statRef.current = {
      nh3: emptyStats(),
      co2: emptyStats(),
      co: emptyStats(),
      alcohol: emptyStats(),
    };
    setStatsDisplay({ ...statRef.current });
    setTermLines([
      {
        html: '<span class="tm">[MEASUREMENT STARTED] Logging data...</span>',
        key: 0,
      },
    ]);
    setIsMeasuring(true);
    measStartRef.current = Date.now();
    setAiText("Measurement in progress...");
  }

  function handleStopAuto() {
    // Auto-completed measurement - save to history
    setIsMeasuring(false);
    saveToHistory();
    setAiText(generateAiSummary());
  }

  async function handleStop() {
    try {
      await fetch(ctlUrl("stop"), { signal: AbortSignal.timeout(2000) });
    } catch {}
    setIsMeasuring(false);
    saveToHistory();
    setAiText(generateAiSummary());
  }

  function saveToHistory() {
    const log = dataLogRef.current;
    if (log.ts.length === 0) return;
    const elapsedSec = Math.floor(
      (Date.now() - measStartRef.current) / 1000
    );
    const gases: GasKey[] = GAS_KEYS.filter(
      (g) => statRef.current[g].n > 0
    );
    if (gases.length === 0) gases.push("nh3");
    const primaryGas: GasKey = gases[0];
    const session: MeasurementSession = {
      id: generateSessionId(),
      startTime: new Date(measStartRef.current).toISOString(),
      endTime: new Date().toISOString(),
      durationSec: elapsedSec,
      gases,
      primaryGas,
      data: JSON.parse(JSON.stringify(log)),
      debugLog: [...debugLogRef.current],
      stats: JSON.parse(JSON.stringify(statRef.current)),
    };
    const newHistory = addSessionToHistory(session);
    setHistory([...newHistory]);
  }

  function generateAiSummary(): string {
    const log = dataLogRef.current;
    if (log.nh3.length < 2) return "Insufficient data for analysis.";
    const n = log.nh3.length;
    const lN = log.nh3[n - 1];
    const fN = log.nh3[0];
    const dN = lN - fN;
    const pk = Math.max(...log.nh3);
    const mn = Math.min(...log.nh3);
    const mean = log.nh3.reduce((a, b) => a + b, 0) / n;
    const eff = pk > 0 ? ((pk - mn) / pk) * 100 : 0;
    let t = `<b>Summary:</b> ${n} samples, ~${Math.round(n * 0.5)}s elapsed.<br><br><b>NH₃:</b> ${fN.toFixed(4)} → ${lN.toFixed(4)} ppm. `;
    if (dN > 0.01)
      t += `<span style="color:#00e676">▲ +${dN.toFixed(4)} ppm RISING.</span>`;
    else if (dN < -0.01)
      t += `<span style="color:#448aff">▼ ${dN.toFixed(4)} ppm ABSORPTION.</span>`;
    else t += `<span style="color:#ffea00">Stable.</span>`;
    t += `<br>Peak: ${pk.toFixed(4)} | Min: ${mn.toFixed(4)} | Mean: ${mean.toFixed(4)} | Eff: ${eff.toFixed(1)}%`;
    t += `<br><br><b>Sensor Note:</b> MQ-135 NH₃ range 10-300ppm. Below 10ppm limited sensitivity.`;
    t += `<br><br><i style="color:#7c4dff">Measurement saved to history. Click "AI Analysis" on the history card below to generate 6 detailed JPG analysis images.</i>`;
    return t;
  }

  async function handleReset() {
    try {
      await fetch(ctlUrl("reset"), { signal: AbortSignal.timeout(2000) });
    } catch {}
    setIsMeasuring(false);
    dataLogRef.current = emptyMeasurementData();
    debugLogRef.current = [];
    statRef.current = {
      nh3: emptyStats(),
      co2: emptyStats(),
      co: emptyStats(),
      alcohol: emptyStats(),
    };
    setStatsDisplay({ ...statRef.current });
    setTermLines([
      {
        html: '<span class="tm">[RESET] Logs cleared. Ready for new measurement.</span>',
        key: 0,
      },
    ]);
    const chart = chartRef.current;
    if (chart) {
      chart.data.labels = [];
      chart.data.datasets.forEach((ds) => (ds.data = []));
      chart.update();
    }
    setElapsed("00:00");
    setAiText("Waiting for measurement data...");
  }

  // ===== Export handlers (live/current measurement) =====
  function exportCurrentCSV() {
    const log = dataLogRef.current;
    if (!log.ts.length) {
      alert("No data! Start measurement first, wait, then export.");
      return;
    }
    const stats = computeAllStats(log);
    const session: MeasurementSession = {
      id: "live_" + Date.now(),
      startTime: log.ts[0],
      endTime: log.ts[log.ts.length - 1],
      durationSec: Math.floor(log.ts.length * 0.5),
      gases: GAS_KEYS,
      primaryGas: "nh3",
      data: JSON.parse(JSON.stringify(log)),
      debugLog: [...debugLogRef.current],
      stats,
    };
    const csv = generateSensorCSV(session);
    downloadFile(csv, `Aerometer_Data_${Date.now()}.csv`, "text/csv;charset=utf-8");
  }

  function exportCurrentDebug() {
    const log = dataLogRef.current;
    if (!log.ts.length) {
      alert("No debug data yet!");
      return;
    }
    const stats = computeAllStats(log);
    const session: MeasurementSession = {
      id: "live_" + Date.now(),
      startTime: log.ts[0],
      endTime: log.ts[log.ts.length - 1],
      durationSec: Math.floor(log.ts.length * 0.5),
      gases: GAS_KEYS,
      primaryGas: "nh3",
      data: JSON.parse(JSON.stringify(log)),
      debugLog: [...debugLogRef.current],
      stats,
    };
    const csv = generateDebugCSV(session);
    downloadFile(csv, `Aerometer_Debug_${Date.now()}.csv`, "text/csv;charset=utf-8");
  }

  function exportCurrentPNG() {
    const log = dataLogRef.current;
    if (!log.ts.length) {
      alert("No data to export! Start a measurement first.");
      return;
    }
    try {
      // Render a FULL-RESOLUTION chart with ALL data points (not downsampled)
      // on an offscreen canvas - shows complete measurement from start to end
      const blob = renderFullChartPNG(log, "nh3", "Current Measurement");
      const fname = `Aerometer_Chart_${Date.now()}.png`;
      downloadBlob(blob, fname);
    } catch (e) {
      alert("PNG export failed: " + (e as Error).message);
    }
  }

  async function buzzer(mode: number) {
    try {
      await fetch(ctlUrl("buzzer", { mode }), {
        signal: AbortSignal.timeout(2000),
      });
    } catch {}
  }

  async function oledMode(mode: number) {
    try {
      await fetch(ctlUrl("oled", { mode }), {
        signal: AbortSignal.timeout(2000),
      });
    } catch {}
  }

  function setCustomDuration() {
    const v = parseInt(customDur);
    const u = parseInt(customUnit);
    if (v > 0) {
      setDuration(v * u);
    }
  }

  // ===== Render =====
  return (
    <div className="aero-body">
      {/* ECO badge */}
      <div className="aero-et">
        <button
          className="aero-eb"
          onClick={() => setEcoOpen(!ecoOpen)}
          aria-label="ECO info"
        >
          {ecoOpen ? "◀" : "▶"}
        </button>
        {ecoOpen && (
          <div className="aero-ep">
            <div style={{ fontWeight: 700, color: "#00e676", marginBottom: 4 }}>
              ECOFLAR Research
            </div>
            <div style={{ color: "var(--t2)" }}>
              Cat Litter Odor Absorption
              <br />
              Efficiency Study
            </div>
            <div style={{ marginTop: 4, color: "var(--t2)", fontSize: ".9em" }}>
              KIR SMAN 1 Plampang
            </div>
          </div>
        )}
      </div>

      {/* Header */}
      <header className="aero-hd">
        <div className="aero-tw">
          <div className="aero-ta">
            {titleSpans.map((s, i) => (
              <span key={i} style={{ ["--d" as string]: s.d + "s" }}>
                {s.c === " " ? "\u00A0" : s.c}
              </span>
            ))}
          </div>
          <div className="aero-st">
            Multi-Gas Analyzer • KIR SMAN 1 Plampang
          </div>
        </div>
        <div className="aero-cn">
          <span
            className={`aero-dt ${connected ? "on" : ""}`}
            aria-hidden
          />
          <span>{statusText}</span>
          <label
            style={{
              marginLeft: 8,
              fontSize: ".78em",
              display: "flex",
              alignItems: "center",
              gap: 3,
              cursor: "pointer",
            }}
          >
            <input
              type="checkbox"
              checked={demoMode}
              onChange={(e) => setDemoMode(e.target.checked)}
              style={{ accentColor: "#7c4dff", width: 14, height: 14 }}
            />
            <span style={{ color: demoMode ? "#7c4dff" : "#8fa3b8" }}>Demo</span>
          </label>
          {!demoMode && (
            <>
              <span style={{ fontSize: ".8em" }}>IP:</span>
              <input
                className="aero-ip"
                value={ipAddress}
                onChange={(e) => setIpAddress(e.target.value)}
                placeholder="172.20.10.2"
              />
            </>
          )}
          <span
            style={{ color: "var(--t2)", fontSize: ".7em", fontFamily: "var(--font-orbitron)" }}
          >
            {lastUpdate}
          </span>
        </div>
      </header>

      {/* Layout */}
      <div className="aero-ly">
        {/* Sidebar */}
        <aside className="aero-sb">
          {/* Gas Selection */}
          <div className="aero-cd2">
            <h3>⚙ Gas Selection</h3>
            <div className="aero-cg">
              {(
                [
                  ["nh3", "cN", "var(--gN)", "NH₃ Ammonia"],
                  ["co2", "cC", "var(--gC)", "CO₂"],
                  ["co", "cCo", "var(--gCo)", "CO"],
                  ["alcohol", "cA", "var(--gA)", "Alcohol"],
                  ["temp", "cT", "var(--gT)", "Temp"],
                  ["humi", "cH", "var(--gH)", "Humidity"],
                ] as const
              ).map(([key, _id, color, label]) => (
                <label key={key}>
                  <input
                    type="checkbox"
                    checked={gasVisible[key as keyof typeof gasVisible]}
                    onChange={(e) =>
                      setGasVisible({
                        ...gasVisible,
                        [key]: e.target.checked,
                      })
                    }
                  />
                  <span
                    className="aero-gd"
                    style={{ background: color }}
                  />
                  {label}
                </label>
              ))}
            </div>
          </div>

          {/* Duration */}
          <div className="aero-cd2">
            <h3>⏱ Duration</h3>
            <div className="aero-dg">
              {[
                [60, "1m"],
                [300, "5m"],
                [600, "10m"],
                [900, "15m"],
                [1800, "30m"],
                [2700, "45m"],
                [3600, "1h"],
                [0, "∞"],
              ].map(([d, label]) => (
                <button
                  key={d}
                  className={`aero-db ${duration === d ? "ac" : ""}`}
                  onClick={() => setDuration(d as number)}
                >
                  {label}
                </button>
              ))}
            </div>
            <div className="aero-cdu">
              <input
                type="number"
                value={customDur}
                onChange={(e) => setCustomDur(e.target.value)}
                placeholder="Custom"
                min={1}
              />
              <select
                value={customUnit}
                onChange={(e) => setCustomUnit(e.target.value)}
              >
                <option value="1">sec</option>
                <option value="60">min</option>
                <option value="3600">hr</option>
              </select>
              <button className="aero-bb" onClick={setCustomDuration}>
                Set
              </button>
            </div>
          </div>

          {/* Control */}
          <div className="aero-cd2">
            <h3>▶ Control</h3>
            <button
              className="aero-bt aero-bg3"
              onClick={handleStart}
              disabled={isMeasuring}
            >
              ▶ START
            </button>
            <button
              className="aero-bt aero-bs3"
              onClick={handleStop}
              disabled={!isMeasuring}
            >
              ■ STOP
            </button>
            <button className="aero-bt aero-br3" onClick={handleReset}>
              ↻ Reset
            </button>
          </div>

          {/* Buzzer */}
          <div className="aero-cd2">
            <h3>🔔 Buzzer</h3>
            <div className="aero-bp2">
              {[
                [0, "Off"],
                [2, "Beep"],
                [3, "Siren"],
                [8, "Birthday"],
                [9, "DoReMi"],
                [10, "Imperial"],
                [11, "Drone↑"],
                [12, "Hover"],
                [13, "Laser"],
                [14, "R2D2"],
                [15, "Connect"],
              ].map(([m, label]) => (
                <button key={m} className="aero-bb" onClick={() => buzzer(m as number)}>
                  {label}
                </button>
              ))}
            </div>
          </div>

          {/* OLED Anim */}
          <div className="aero-cd2">
            <h3>💻 OLED Anim</h3>
            <div className="aero-bp2">
              {[
                [0, "Data"],
                [1, "Ball"],
                [2, "Scroll"],
                [3, "Heart"],
                [4, "Wave"],
                [5, "Matrix"],
                [6, "Spectrum"],
                [7, "Particles"],
                [8, "Clock"],
                [9, "Face"],
                [10, "Auto"],
              ].map(([m, label]) => (
                <button key={m} className="aero-bb" onClick={() => oledMode(m as number)}>
                  {label}
                </button>
              ))}
            </div>
          </div>

          {/* Timer */}
          <div className="aero-cd2">
            <h3>Timer</h3>
            <div className="aero-tb">
              <TimerSVG elapsed={elapsed} />
              <div
                className="aero-td2"
                dangerouslySetInnerHTML={{
                  __html:
                    elapsed.split("/")[0] +
                    (elapsed.includes("/")
                      ? `<small>elapsed ${elapsed.slice(elapsed.indexOf("/"))}</small>`
                      : "<small>elapsed / total</small>"),
                }}
              />
            </div>
          </div>

          {/* Values — NH3 + Temp + Humi only (per megaprompt spec) */}
          <div className="aero-cd2">
            <h3>📊 Values (NH3-Only)</h3>
            <div className="aero-vg">
              <ValueItem
                label="NH₃ ppm"
                value={values.nh3.toFixed(4)}
                borderColor="var(--gN)"
                badge={badgeStr(values.nh3, "nh3")}
              />
              <ValueItem
                label="Temp °C"
                value={values.temp.toFixed(2)}
                borderColor="var(--gT)"
              />
              <ValueItem
                label="RH %"
                value={values.humi.toFixed(2)}
                borderColor="var(--gH)"
              />
            </div>
            <div style={{ marginTop: 6, fontSize: ".72em" }}>
              <div style={{ display: "flex", justifyContent: "space-between" }}>
                <span>ΔNH₃:</span>
                <span style={{ color: "var(--gN)", fontFamily: "var(--font-orbitron)" }}>
                  {values.dN.toFixed(4)}
                </span>
              </div>
              <div style={{ display: "flex", justifyContent: "space-between" }}>
                <span>Rs/R0:</span>
                <span style={{ fontFamily: "var(--font-orbitron)" }}>
                  {values.vR.toFixed(5)}
                </span>
              </div>
            </div>
          </div>
        </aside>

        {/* Main */}
        <main className="aero-mn">
          {/* Chart */}
          <div className="aero-cw">
            <canvas ref={chartCanvasRef} id="mCh" />
          </div>

          {/* Chart controls - smoothing + display options */}
          <div
            style={{
              display: "flex",
              gap: "8px",
              flexWrap: "wrap",
              alignItems: "center",
              padding: "6px 10px",
              background: "var(--cd)",
              border: "1px solid var(--bd)",
              borderRadius: "8px",
              fontSize: ".76em",
            }}
          >
            <span style={{ color: "var(--t2)" }}>📊 Chart:</span>
            <label
              style={{
                display: "flex",
                alignItems: "center",
                gap: 4,
                cursor: "pointer",
                color: smoothing ? "var(--ac)" : "var(--t2)",
              }}
            >
              <input
                type="checkbox"
                checked={smoothing}
                onChange={(e) => setSmoothing(e.target.checked)}
                style={{ accentColor: "var(--ac)", width: 13, height: 13 }}
              />
              EMA Smoothing
            </label>
            {smoothing && (
              <label
                style={{
                  display: "flex",
                  alignItems: "center",
                  gap: 4,
                  color: "var(--t2)",
                }}
              >
                α={smoothingAlpha.toFixed(2)}
                <input
                  type="range"
                  min="0.05"
                  max="0.8"
                  step="0.05"
                  value={smoothingAlpha}
                  onChange={(e) => setSmoothingAlpha(parseFloat(e.target.value))}
                  style={{ width: 80, accentColor: "var(--ac)" }}
                />
              </label>
            )}
            <span style={{ color: "var(--t2)", marginLeft: "auto" }}>
              📉 Auto-downsampled (LTTB) for clear trends · Full data saved for
              CSV/PNG
            </span>
          </div>

          {/* Export buttons - NOW WORKING */}
          <div className="aero-br2">
            <button className="aero-bm aero-bc3" onClick={exportCurrentCSV}>
              📥 Export CSV
            </button>
            <button className="aero-bm aero-bp3" onClick={exportCurrentPNG}>
              📷 Export PNG (Full Resolution)
            </button>
            <button className="aero-bm aero-bd3" onClick={exportCurrentDebug}>
              📄 Debug CSV
            </button>
          </div>

          {/* Statistics grid — NH3 only (per megaprompt spec) */}
          <div className="aero-sg">
            {(["nh3"] as GasKey[]).map((gas) => {
              const s = statsDisplay[gas];
              const cfg = GAS_CONFIG[gas];
              const mean = s.n > 0 ? s.mean : 0;
              const sd =
                s.n > 1 ? s.stdDev : 0;
              const dl = s.peak - (s.min === Infinity ? 0 : s.min);
              const ef = s.peak > 0 ? (dl / s.peak) * 100 : 0;
              const sv = s.start;
              const lv = s.n > 0 ? (dataLogRef.current[gas][s.n - 1] || 0) : 0;
              const tr = s.n > 1 ? lv - sv : 0;
              const cv = mean > 0 ? (sd / mean) * 100 : 0;
              return (
                <div key={gas} className="aero-sc">
                  <h4 style={{ color: cfg.color }}>{cfg.name}</h4>
                  <div className="aero-sr">
                    <span>Peak</span>
                    <span className="sv">{s.peak.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>Min</span>
                    <span className="sv">
                      {s.min === Infinity ? "—" : s.min.toFixed(4)}
                    </span>
                  </div>
                  <div className="aero-sr">
                    <span>Mean</span>
                    <span className="sv">{mean.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>StdDev</span>
                    <span className="sv">{sd.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>CV%</span>
                    <span className="sv">{cv.toFixed(2)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>Start</span>
                    <span className="sv">{sv.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>Now</span>
                    <span className="sv">{lv.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>Delta</span>
                    <span className="sv">{dl.toFixed(4)}</span>
                  </div>
                  <div className="aero-sr">
                    <span>Eff%</span>
                    <span className="sv">{ef.toFixed(1)}%</span>
                  </div>
                  <div className="aero-sr">
                    <span>Trend</span>
                    <span
                      className="sv"
                      style={{ color: tr >= 0 ? "#00e676" : "#ff1744" }}
                    >
                      {tr >= 0 ? "+" : ""}
                      {tr.toFixed(4)}
                    </span>
                  </div>
                </div>
              );
            })}
          </div>

          {/* AI Analysis box */}
          <div className="aero-ab">
            <h3>🤖 AI Analysis</h3>
            <div
              dangerouslySetInnerHTML={{ __html: aiText }}
              style={{ color: "var(--t2)" }}
            />
          </div>

          {/* Serial monitor */}
          <div className="aero-cd2">
            <h3>🖥 Serial Monitor</h3>
            <div className="aero-term">
              {termLines.map((line) => (
                <div
                  key={line.key}
                  dangerouslySetInnerHTML={{ __html: line.html }}
                />
              ))}
            </div>
          </div>

          {/* History section */}
          <HistorySection history={history} setHistory={setHistory} />
        </main>
      </div>
    </div>
  );
}

// ===== Helper components =====
function ValueItem({
  label,
  value,
  borderColor,
  badge,
}: {
  label: string;
  value: string;
  borderColor: string;
  badge?: string;
}) {
  return (
    <div className="aero-vi" style={{ borderColor }}>
      <div className="lb">{label}</div>
      <div className="nm">
        {value}
        {badge && <span className={`aero-bg2 ${badge}`} dangerouslySetInnerHTML={{ __html: "" }} />}
      </div>
    </div>
  );
}

function badgeStr(v: number, gas: GasKey): string {
  const c = badgeClass(v, gas);
  return c;
}

function TimerSVG({ elapsed }: { elapsed: string }) {
  // Parse elapsed seconds
  const parts = elapsed.split("/")[0];
  const [m, s] = parts.split(":").map((x) => parseInt(x) || 0);
  const el = m * 60 + s;
  const sa = (el % 60) * 6;
  const ma = (el / 60 % 60) * 6;
  const ha = (el / 3600 % 12) * 30;
  const toXY = (deg: number, len: number): [number, number] => {
    const r = (deg * Math.PI) / 180;
    return [25 + Math.sin(r) * len, 25 - Math.cos(r) * len];
  };
  const [x2s, y2s] = toXY(sa, 19);
  const [x2m, y2m] = toXY(ma, 17);
  const [x2h, y2h] = toXY(ha, 13);
  return (
    <svg width={52} height={52} viewBox="0 0 50 50">
      <circle
        cx={25}
        cy={25}
        r={22}
        fill="none"
        stroke="#1d3557"
        strokeWidth={2}
      />
      <line
        x1={25}
        y1={25}
        x2={x2h}
        y2={y2h}
        stroke="#4fc3f7"
        strokeWidth={2}
        strokeLinecap="round"
      />
      <line
        x1={25}
        y1={25}
        x2={x2m}
        y2={y2m}
        stroke="#00e676"
        strokeWidth={1.5}
        strokeLinecap="round"
      />
      <line
        x1={25}
        y1={25}
        x2={x2s}
        y2={y2s}
        stroke="#ff1744"
        strokeWidth={0.8}
        strokeLinecap="round"
      />
    </svg>
  );
}

// ===== Full-resolution chart PNG renderer =====
// Renders ALL data points (no downsampling) on a high-res canvas
// Shows complete measurement from start to end with annotations
export function renderFullChartPNG(
  log: MeasurementData,
  primaryGas: GasKey,
  title: string
): Blob {
  const W = 1600;
  const H = 800;
  const canvas = document.createElement("canvas");
  canvas.width = W;
  canvas.height = H;
  const ctx = canvas.getContext("2d")!;

  const data = log[primaryGas];
  const stats = computeAllStats(log)[primaryGas];
  const gasColor = GAS_CONFIG[primaryGas].color;
  const gasName = GAS_CONFIG[primaryGas].name;

  // Background
  ctx.fillStyle = "#060d1f";
  ctx.fillRect(0, 0, W, H);

  // Header
  ctx.fillStyle = "#0d1a35";
  ctx.fillRect(0, 0, W, 80);
  ctx.fillStyle = "#4fc3f7";
  ctx.font = "bold 26px 'Orbitron', monospace";
  ctx.textAlign = "left";
  ctx.fillText("AEROMETER MGA", 24, 36);
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "14px 'Inter', sans-serif";
  ctx.fillText(
    `Full-Resolution Real-time Graph — ${title} — ${gasName}`,
    24,
    60
  );

  // Session info right
  ctx.fillStyle = "#e8ecf1";
  ctx.font = "12px 'Inter', sans-serif";
  ctx.textAlign = "right";
  ctx.fillText(`Samples: ${data.length}`, W - 24, 32);
  ctx.fillText(
    `Duration: ${Math.floor(data.length * 0.5)}s`,
    W - 24,
    50
  );
  ctx.fillText(
    `Peak: ${stats.peak.toFixed(4)} | Min: ${stats.min === Infinity ? 0 : stats.min.toFixed(4)} | Mean: ${stats.mean.toFixed(4)}`,
    W - 24,
    68
  );

  if (data.length === 0) {
    ctx.fillStyle = "#8fa3b8";
    ctx.font = "18px 'Inter', sans-serif";
    ctx.textAlign = "center";
    ctx.fillText("No data", W / 2, H / 2);
    return new Blob([dataURLToBytes(canvas.toDataURL("image/png"))], {
      type: "image/png",
    });
  }

  // Chart area
  const cx = 90;
  const cy = 120;
  const cw = W - 320;
  const ch = H - 220;

  ctx.fillStyle = "#0d1a35";
  ctx.fillRect(cx, cy, cw, ch);
  ctx.strokeStyle = "#1d3557";
  ctx.lineWidth = 1;
  ctx.strokeRect(cx, cy, cw, ch);

  const maxV = stats.peak * 1.1 || 1;
  const minV = Math.max(0, (stats.min === Infinity ? 0 : stats.min) * 0.9);
  const range = maxV - minV || 1;

  // Grid
  ctx.strokeStyle = "#1a2a4a";
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "11px 'Orbitron', monospace";
  ctx.textAlign = "right";
  for (let i = 0; i <= 6; i++) {
    const y = cy + (ch / 6) * i;
    ctx.beginPath();
    ctx.moveTo(cx, y);
    ctx.lineTo(cx + cw, y);
    ctx.stroke();
    const val = maxV - (range / 6) * i;
    ctx.fillText(val.toFixed(3), cx - 6, y + 3);
  }

  // X axis labels - show elapsed time at regular intervals
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "11px 'Inter', sans-serif";
  ctx.textAlign = "center";
  const xLabelCount = Math.min(12, data.length);
  for (let i = 0; i < xLabelCount; i++) {
    const idx = Math.floor((i / (xLabelCount - 1)) * (data.length - 1));
    const x = cx + (cw / (data.length - 1 || 1)) * idx;
    const elapsed = Math.floor(idx * 0.5);
    const m = Math.floor(elapsed / 60);
    const s = elapsed % 60;
    const label =
      m > 0
        ? `${m}m${String(s).padStart(2, "0")}s`
        : `${s}s`;
    ctx.fillText(label, x, cy + ch + 18);
  }

  // Mean line
  const meanY = cy + ch - ((stats.mean - minV) / range) * ch;
  ctx.strokeStyle = "#ffea00aa";
  ctx.lineWidth = 1.5;
  ctx.setLineDash([8, 5]);
  ctx.beginPath();
  ctx.moveTo(cx, meanY);
  ctx.lineTo(cx + cw, meanY);
  ctx.stroke();
  ctx.setLineDash([]);
  ctx.fillStyle = "#ffea00";
  ctx.font = "bold 11px 'Orbitron', monospace";
  ctx.textAlign = "left";
  ctx.fillText(`Mean: ${stats.mean.toFixed(4)}`, cx + 8, meanY - 5);

  // Data line - ALL points, no downsampling
  ctx.strokeStyle = gasColor;
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  for (let i = 0; i < data.length; i++) {
    const x = cx + (cw / (data.length - 1 || 1)) * i;
    const y = cy + ch - ((data[i] - minV) / range) * ch;
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.stroke();

  // Fill area
  ctx.lineTo(cx + cw, cy + ch);
  ctx.lineTo(cx, cy + ch);
  ctx.closePath();
  ctx.fillStyle = gasColor + "22";
  ctx.fill();

  // Find peak and min indices
  let peakIdx = 0;
  let minIdx = 0;
  for (let i = 1; i < data.length; i++) {
    if (data[i] > data[peakIdx]) peakIdx = i;
    if (data[i] < data[minIdx]) minIdx = i;
  }

  // Peak marker
  const px = cx + (cw / (data.length - 1 || 1)) * peakIdx;
  const py = cy + ch - ((data[peakIdx] - minV) / range) * ch;
  ctx.fillStyle = "#00e676";
  ctx.beginPath();
  ctx.arc(px, py, 7, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = "#fff";
  ctx.lineWidth = 1.5;
  ctx.stroke();
  ctx.fillStyle = "#00e676";
  ctx.font = "bold 12px 'Orbitron', monospace";
  ctx.textAlign = "center";
  ctx.fillText(
    `PEAK ${data[peakIdx].toFixed(4)} @ ${(peakIdx * 0.5).toFixed(1)}s`,
    px,
    py - 14
  );

  // Min marker
  const mx = cx + (cw / (data.length - 1 || 1)) * minIdx;
  const my = cy + ch - ((data[minIdx] - minV) / range) * ch;
  ctx.fillStyle = "#ff1744";
  ctx.beginPath();
  ctx.arc(mx, my, 7, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = "#fff";
  ctx.stroke();
  ctx.fillStyle = "#ff1744";
  ctx.font = "bold 12px 'Orbitron', monospace";
  ctx.fillText(
    `MIN ${data[minIdx].toFixed(4)} @ ${(minIdx * 0.5).toFixed(1)}s`,
    mx,
    my + 24
  );

  // Detect sharp transitions (>2 stdDev) - mark with X
  ctx.strokeStyle = "#18ffff";
  ctx.lineWidth = 1.5;
  let riseCount = 0;
  let dropCount = 0;
  for (let i = 1; i < data.length; i++) {
    const diff = data[i] - data[i - 1];
    if (Math.abs(diff) > stats.stdDev * 2) {
      const x = cx + (cw / (data.length - 1 || 1)) * i;
      const y = cy + ch - ((data[i] - minV) / range) * ch;
      ctx.beginPath();
      ctx.moveTo(x - 4, y - 4);
      ctx.lineTo(x + 4, y + 4);
      ctx.moveTo(x + 4, y - 4);
      ctx.lineTo(x - 4, y + 4);
      ctx.stroke();
      if (diff > 0) riseCount++;
      else dropCount++;
    }
  }

  // Axis labels
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "13px 'Inter', sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(`${gasName} (ppm)`, cx, cy - 8);
  ctx.textAlign = "center";
  ctx.fillText("Time elapsed", cx + cw / 2, cy + ch + 42);

  // Right info panel
  const px2 = cx + cw + 20;
  const py2 = cy;
  ctx.fillStyle = "#112240";
  ctx.fillRect(px2, py2, 280, ch);
  ctx.strokeStyle = "#1d3557";
  ctx.strokeRect(px2, py2, 280, ch);

  ctx.fillStyle = "#4fc3f7";
  ctx.font = "bold 14px 'Inter', sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("STATISTICAL VALUES", px2 + 12, py2 + 24);

  const rows: [string, string, string][] = [
    ["Peak", stats.peak.toFixed(4), "#00e676"],
    ["Min", (stats.min === Infinity ? 0 : stats.min).toFixed(4), "#ff1744"],
    ["Mean", stats.mean.toFixed(4), "#ffea00"],
    ["Std Dev", stats.stdDev.toFixed(4), "#4fc3f7"],
    ["CV %", stats.cv.toFixed(2) + "%", "#18ffff"],
    ["Start", stats.start.toFixed(4), "#8fa3b8"],
    ["Now", stats.now.toFixed(4), "#e8ecf1"],
    ["Delta", stats.delta.toFixed(4), "#7c4dff"],
    ["Eff %", stats.eff.toFixed(1) + "%", "#00e676"],
    ["Trend", (stats.trend >= 0 ? "+" : "") + stats.trend.toFixed(4), stats.trend >= 0 ? "#00e676" : "#ff1744"],
    ["Samples", String(stats.n), "#8fa3b8"],
    ["Rise pts", String(riseCount), "#18ffff"],
    ["Drop pts", String(dropCount), "#18ffff"],
  ];
  rows.forEach((r, i) => {
    const yy = py2 + 52 + i * 24;
    ctx.fillStyle = r[2];
    ctx.font = "12px 'Inter', sans-serif";
    ctx.fillText(r[0], px2 + 12, yy);
    ctx.fillStyle = "#e8ecf1";
    ctx.font = "bold 12px 'Orbitron', monospace";
    ctx.textAlign = "right";
    ctx.fillText(r[1], px2 + 268, yy);
    ctx.textAlign = "left";
  });

  // Footer
  ctx.fillStyle = "#0d1a35";
  ctx.fillRect(0, H - 40, W, 40);
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "11px 'Inter', sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(
    "ECOFLAR Research - Cat Litter Odor Absorption Efficiency Study | KIR SMAN 1 Plampang",
    24,
    H - 16
  );
  ctx.textAlign = "right";
  ctx.fillText(
    `Full Resolution — All ${data.length} data points rendered`,
    W - 24,
    H - 16
  );

  return new Blob([dataURLToBytes(canvas.toDataURL("image/png"))], {
    type: "image/png",
  });
}

function dataURLToBytes(dataUrl: string): Uint8Array {
  const base64 = dataUrl.split(",")[1];
  const bin = atob(base64);
  const len = bin.length;
  const bytes = new Uint8Array(len);
  for (let i = 0; i < len; i++) bytes[i] = bin.charCodeAt(i);
  return bytes;
}
