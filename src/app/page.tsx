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
import HistorySection from "@/components/HistorySection";

const MAX_POINTS = 720;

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

  const [ipAddress, setIpAddress] = useState("172.20.10.2");
  const [duration, setDuration] = useState(3600);
  const [customDur, setCustomDur] = useState("");
  const [customUnit, setCustomUnit] = useState("60");

  const [gasVisible, setGasVisible] = useState({
    nh3: true,
    co2: true,
    co: false,
    alcohol: false,
    temp: true,
    humi: false,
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
  const dataUrl = useCallback(() => {
    if (demoMode) return "/api/mock-data";
    return `http://${ipAddress.trim()}/data`;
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
      return `http://${ipAddress.trim()}/${cmd}${p}`;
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
      backgroundColor: color + "15",
      borderWidth: 2,
      pointRadius: 0,
      pointHoverRadius: 3,
      fill: true,
      tension: 0.3,
      hidden,
      yAxisID: yAxisID as string | undefined,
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
        animation: { duration: 0 },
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
            beginAtZero: false,
            ticks: { color: "#888", font: { size: 9 } },
            grid: { color: "#1a1a3a" },
            title: {
              display: true,
              text: "Gas ppm",
              color: "#888",
            },
          },
          y2: {
            position: "right",
            beginAtZero: false,
            ticks: { color: "#888", font: { size: 9 } },
            grid: { drawOnChartArea: false },
            title: { display: true, text: "Temp/RH", color: "#888" },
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

  // ===== Load history on mount =====
  useEffect(() => {
    setHistory(loadHistory());
  }, []);

  // ===== Fetch loop =====
  useEffect(() => {
    let active = true;
    let timer: ReturnType<typeof setTimeout>;

    async function fetchData() {
      if (!active) return;
      try {
        const controller = new AbortController();
        const to = setTimeout(() => controller.abort(), 3000);
        const res = await fetch(dataUrl(), { signal: controller.signal });
        clearTimeout(to);
        if (!res.ok) throw new Error("HTTP " + res.status);
        const d = await res.json();
        retryDelayRef.current = 500;

        setConnected(true);
        setStatusText("Connected");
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

        // Update chart
        const chart = chartRef.current;
        if (chart) {
          const t = new Date();
          chart.data.labels.push(
            t.toLocaleTimeString("id-ID", {
              hour: "2-digit",
              minute: "2-digit",
              second: "2-digit",
            })
          );
          const arr = [
            gasVisible.nh3 ? nh3 : null,
            gasVisible.co2 ? co2 : null,
            gasVisible.co ? co : null,
            gasVisible.alcohol ? alc : null,
            gasVisible.temp ? temp : null,
            gasVisible.humi ? humi : null,
          ];
          arr.forEach((x, i) => {
            chart.data.datasets[i].data.push(x);
          });
          if (chart.data.labels.length > MAX_POINTS) {
            chart.data.labels.shift();
            chart.data.datasets.forEach((ds) => ds.data.shift());
          }
          chart.update("none");
        }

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
        setConnected(false);
        setStatusText("Reconnecting...");
        retryDelayRef.current = Math.min(retryDelayRef.current * 1.3, 3000);
      }
      timer = setTimeout(fetchData, Math.max(retryDelayRef.current, 500));
    }

    timer = setTimeout(fetchData, 500);
    return () => {
      active = false;
      clearTimeout(timer);
    };
  }, [dataUrl, isMeasuring, gasVisible]);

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
    const chart = chartRef.current;
    if (!chart || !chart.canvas) {
      alert("Chart not ready!");
      return;
    }
    try {
      const canvas = chart.canvas;
      const dataUrl = canvas.toDataURL("image/png");
      const a = document.createElement("a");
      a.href = dataUrl;
      a.download = `Aerometer_Chart_${Date.now()}.png`;
      document.body.appendChild(a);
      a.click();
      setTimeout(() => document.body.removeChild(a), 500);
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

          {/* Values */}
          <div className="aero-cd2">
            <h3>📊 Values</h3>
            <div className="aero-vg">
              <ValueItem
                label="NH₃ ppm"
                value={values.nh3.toFixed(4)}
                borderColor="var(--gN)"
                badge={badgeStr(values.nh3, "nh3")}
              />
              <ValueItem
                label="CO₂ ppm"
                value={values.co2.toFixed(1)}
                borderColor="var(--gC)"
                badge={badgeStr(values.co2, "co2")}
              />
              <ValueItem
                label="CO ppm"
                value={values.co.toFixed(4)}
                borderColor="var(--gCo)"
                badge={badgeStr(values.co, "co")}
              />
              <ValueItem
                label="Alc ppm"
                value={values.alcohol.toFixed(4)}
                borderColor="var(--gA)"
                badge={badgeStr(values.alcohol, "alcohol")}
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
                <span>ΔCO₂:</span>
                <span style={{ color: "var(--gC)", fontFamily: "var(--font-orbitron)" }}>
                  {values.dC.toFixed(2)}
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

          {/* Export buttons - NOW WORKING */}
          <div className="aero-br2">
            <button className="aero-bm aero-bc3" onClick={exportCurrentCSV}>
              📥 Export CSV
            </button>
            <button className="aero-bm aero-bp3" onClick={exportCurrentPNG}>
              📷 Export PNG
            </button>
            <button className="aero-bm aero-bd3" onClick={exportCurrentDebug}>
              📄 Debug CSV
            </button>
          </div>

          {/* Statistics grid */}
          <div className="aero-sg">
            {GAS_KEYS.map((gas) => {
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
