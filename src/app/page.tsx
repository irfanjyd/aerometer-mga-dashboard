"use client";

import { useEffect, useRef, useState, useCallback } from "react";
import Chart from "chart.js/auto";
import {
  MeasurementData, GasKey, GasStats, GAS_CONFIG, GAS_KEYS,
  emptyStats, emptyMeasurementData,
} from "@/lib/aero-types";
import { updateStat, computeAllStats, badgeClass } from "@/lib/aero-stats";
import { generateSensorCSV, generateDebugCSV, downloadFile, downloadBlob } from "@/lib/aero-csv";
import { loadHistory, addSessionToHistory, generateSessionId } from "@/lib/aero-history";
import { lttbDownsample, emaSmooth, Point } from "@/lib/aero-chart";
import { renderFullChartPNG } from "@/lib/aero-chart-render";
import HistorySection from "@/components/HistorySection";

const MAX_LOG = 20000;

export default function Home() {
  const [ecoOpen, setEcoOpen] = useState(false);
  const [demoMode, setDemoMode] = useState(false);
  const [ipAddress, setIpAddress] = useState("172.20.10.2");
  const [duration, setDuration] = useState(3600);
  const [customDur, setCustomDur] = useState("");
  const [customUnit, setCustomUnit] = useState("60");
  const [gasVisible, setGasVisible] = useState({ nh3: true, co2: false, co: false, alcohol: false, temp: true, humi: true });
  const [smoothing, setSmoothing] = useState(true);
  const [smoothingAlpha, setSmoothingAlpha] = useState(0.3);
  const [isMeasuring, setIsMeasuring] = useState(false);
  const [connected, setConnected] = useState(false);
  const [statusText, setStatusText] = useState("Disconnected");
  const [lastUpdate, setLastUpdate] = useState("");
  const [elapsed, setElapsed] = useState("00:00");
  const [values, setValues] = useState({ nh3: 0, co2: 0, co: 0, alcohol: 0, temp: 0, humi: 0, dN: 0, dC: 0, vR: 0 });
  const [statsDisplay, setStatsDisplay] = useState<Record<GasKey, GasStats>>({ nh3: emptyStats(), co2: emptyStats(), co: emptyStats(), alcohol: emptyStats() });
  const [aiText, setAiText] = useState("Waiting for measurement data...");
  const [history, setHistory] = useState<MeasurementData[] extends never[] ? never : any[]>([]);
  const [termLines, setTermLines] = useState<{ html: string; key: number }[]>([{ html: '<span class="tm">[AEROMETER MGA] Debug terminal ready. Start measurement to see data...</span>', key: 0 }]);

  const chartRef = useRef<Chart | null>(null);
  const chartCanvasRef = useRef<HTMLCanvasElement | null>(null);
  const measStartRef = useRef(0);
  const dataLogRef = useRef<MeasurementData>(emptyMeasurementData());
  const debugLogRef = useRef<{ t: string; m: string }[]>([]);
  const statRef = useRef<Record<GasKey, GasStats>>({ nh3: emptyStats(), co2: emptyStats(), co: emptyStats(), alcohol: emptyStats() });
  const termKeyRef = useRef(0);
  const retryDelayRef = useRef(1000);

  const dataUrl = useCallback(() => {
    if (demoMode) return "/api/mock-data";
    return `http://${ipAddress.trim()}/data`;
  }, [demoMode, ipAddress]);

  const ctlUrl = useCallback((cmd: string, params?: Record<string, string | number>) => {
    const p = params ? "?" + Object.entries(params).map(([k, v]) => `${k}=${v}`).join("&") : "";
    if (demoMode) return `/api/mock-data?cmd=${cmd}${p ? "&" + p.slice(1) : ""}`;
    return `http://${ipAddress.trim()}/${cmd}${p}`;
  }, [demoMode, ipAddress]);

  const sendControl = useCallback(async (cmd: string, params?: Record<string, string | number>) => {
    try {
      await fetch(ctlUrl(cmd, params), { method: "GET", signal: AbortSignal.timeout(3000), mode: demoMode ? "same-origin" : "cors" });
    } catch (e) { console.warn(`Control ${cmd} failed:`, e); }
  }, [ctlUrl, demoMode]);

  // Chart init
  useEffect(() => {
    if (!chartCanvasRef.current) return;
    const mk = (label: string, color: string, hidden = false, yAxisID?: string) => ({
      label, data: [] as (number | null)[], borderColor: color,
      backgroundColor: (ctx: { chart: Chart }) => {
        const c = ctx.chart; const { ctx: cx, chartArea } = c;
        if (!chartArea) return color + "15";
        const g = cx.createLinearGradient(0, chartArea.top, 0, chartArea.bottom);
        g.addColorStop(0, color + "55"); g.addColorStop(0.5, color + "22"); g.addColorStop(1, color + "05");
        return g;
      },
      borderWidth: 2.5, pointRadius: 0, pointHoverRadius: 5, pointHoverBackgroundColor: color,
      pointHoverBorderColor: "#fff", pointHoverBorderWidth: 2, fill: true, tension: 0.4, hidden,
      yAxisID: yAxisID as string | undefined,
    });
    const chart = new Chart(chartCanvasRef.current, {
      type: "line",
      data: { labels: [], datasets: [
        mk("NH₃", "#10b981"), mk("CO₂", "#06b6d4", true), mk("CO", "#f59e0b", true),
        mk("Alcohol", "#8b5cf6", true), mk("Temp (°C)", "#ef4444", true, "y2"), mk("RH (%)", "#3b82f6", true, "y2"),
      ]},
      options: {
        animation: { duration: 400, easing: "easeInOutQuart" as const },
        responsive: true, maintainAspectRatio: false,
        interaction: { mode: "index", intersect: false },
        scales: {
          x: { ticks: { color: "#6b7280", font: { size: 9, family: "Inter" }, maxTicksLimit: 12 }, grid: { color: "#1f2937" } },
          y: { position: "left", suggestedMin: 0, suggestedMax: 10, ticks: { color: "#6b7280", font: { size: 9, family: "Inter" } }, grid: { color: "#1f2937" }, title: { display: true, text: "NH₃ (ppm)", color: "#10b981", font: { family: "Inter", size: 11 } } },
          y2: { position: "right", suggestedMin: 20, suggestedMax: 40, ticks: { color: "#6b7280", font: { size: 9, family: "Inter" } }, grid: { drawOnChartArea: false }, title: { display: true, text: "Temp/RH", color: "#6b7280", font: { family: "Inter", size: 11 } } },
        },
        plugins: {
          legend: { labels: { color: "#f3f4f6", font: { size: 11, family: "Inter" }, usePointStyle: true, pointStyle: "circle" } },
          tooltip: { backgroundColor: "#111827ee", titleColor: "#10b981", bodyColor: "#f3f4f6", borderColor: "#10b981", borderWidth: 1, padding: 10, titleFont: { family: "Inter" }, bodyFont: { family: "JetBrains Mono", size: 11 }, callbacks: { label: (c: { dataset: { label?: string }; parsed: { y: number | null } }) => `${c.dataset.label}: ${c.parsed.y != null ? c.parsed.y.toFixed(4) : "—"}` } },
        },
      },
    });
    chartRef.current = chart;
    return () => { chart.destroy(); chartRef.current = null; };
  }, []);

  useEffect(() => {
    const c = chartRef.current; if (!c) return;
    c.data.datasets[0].hidden = !gasVisible.nh3; c.data.datasets[1].hidden = !gasVisible.co2;
    c.data.datasets[2].hidden = !gasVisible.co; c.data.datasets[3].hidden = !gasVisible.alcohol;
    c.data.datasets[4].hidden = !gasVisible.temp; c.data.datasets[5].hidden = !gasVisible.humi;
    c.update("none");
  }, [gasVisible]);

  useEffect(() => { setHistory(loadHistory()); }, []);

  const rebuildChart = useCallback(() => {
    const c = chartRef.current; if (!c) return;
    const log = dataLogRef.current; const n = log.ts.length; if (n === 0) return;
    const raw = [
      { values: log.nh3, visible: gasVisible.nh3 }, { values: log.co2, visible: gasVisible.co2 },
      { values: log.co, visible: gasVisible.co }, { values: log.alcohol, visible: gasVisible.alcohol },
      { values: log.temp, visible: gasVisible.temp }, { values: log.humi, visible: gasVisible.humi },
    ];
    const proc = raw.map(s => ({ ...s, processed: smoothing ? emaSmooth(s.values, smoothingAlpha) : s.values }));
    const ref = proc.find(s => s.visible) || proc[0];
    const pts: Point[] = ref.processed.map((v, i) => ({ x: i, y: v }));
    const sampled = lttbDownsample(pts, 280);
    const idx = sampled.map(p => p.x);
    c.data.labels = idx.map(i => {
      const ts = new Date(log.ts[i]);
      if (n > 3600) return ts.toLocaleTimeString("id-ID", { hour: "2-digit", minute: "2-digit", second: "2-digit" });
      const e = Math.floor((ts.getTime() - new Date(log.ts[0]).getTime()) / 1000);
      return `${String(Math.floor(e / 60)).padStart(2, "0")}:${String(e % 60).padStart(2, "0")}`;
    });
    proc.forEach((s, i) => { c.data.datasets[i].data = idx.map(j => s.processed[j] ?? null); });
    const nh3v = proc[0].processed.filter(v => v != null && !isNaN(v));
    if (nh3v.length > 0) {
      const dMin = Math.min(...nh3v), dMax = Math.max(...nh3v), dR = dMax - dMin;
      const ys = c.options.scales?.y as { suggestedMin?: number; suggestedMax?: number } | undefined;
      if (ys) { if (dR < 5) { const ct = (dMin + dMax) / 2; ys.suggestedMin = Math.max(0, ct - 2.5); ys.suggestedMax = ct + 2.5; } else { ys.suggestedMin = Math.max(0, dMin - dR * 0.15); ys.suggestedMax = dMax + dR * 0.15; } }
    }
    c.update("none");
  }, [gasVisible, smoothing, smoothingAlpha]);

  useEffect(() => { rebuildChart(); }, [smoothing, smoothingAlpha, rebuildChart]);

  // Fetch loop
  useEffect(() => {
    let active = true; let timer: ReturnType<typeof setTimeout>; let errs = 0;
    async function fetchData() {
      if (!active) return;
      try {
        const ctrl = new AbortController(); const to = setTimeout(() => ctrl.abort(), 5000);
        const res = await fetch(dataUrl(), { signal: ctrl.signal, cache: "no-store", mode: demoMode ? "same-origin" : "cors" });
        clearTimeout(to); if (!res.ok) throw new Error("HTTP " + res.status);
        const d = await res.json();
        errs = 0; retryDelayRef.current = 1000;
        if (!connected) { setConnected(true); setStatusText("Connected"); }
        setLastUpdate(new Date().toLocaleTimeString("id-ID"));
        const { nh3, co2, co, alcohol: alc, temp, humi } = d.mq135;
        const delta = d.delta || {}, ratio = d.mq135.ratio, adc = d.mq135.adc, vout = d.mq135.vout, rs = d.mq135.rs;
        setValues({ nh3, co2, co, alcohol: alc, temp, humi, dN: delta.nh3 || 0, dC: delta.co2 || 0, vR: ratio });
        rebuildChart();
        if (isMeasuring) {
          statRef.current.nh3 = updateStat(statRef.current.nh3, nh3); statRef.current.co2 = updateStat(statRef.current.co2, co2);
          statRef.current.co = updateStat(statRef.current.co, co); statRef.current.alcohol = updateStat(statRef.current.alcohol, alc);
          setStatsDisplay({ ...statRef.current });
        }
        const ts = new Date().toISOString(); const log = dataLogRef.current;
        log.ts.push(ts); log.nh3.push(nh3); log.co2.push(co2); log.co.push(co); log.alcohol.push(alc);
        log.temp.push(temp); log.humi.push(humi); log.adc.push(adc); log.vout.push(vout); log.rs.push(rs); log.ratio.push(ratio);
        log.dN.push(delta.nh3 || 0); log.dC.push(delta.co2 || 0); log.dCo.push(delta.co || 0); log.dA.push(delta.alcohol || 0);
        if (log.ts.length > MAX_LOG) { const cut = log.ts.length - MAX_LOG; (Object.keys(log) as (keyof MeasurementData)[]).forEach(k => { log[k] = log[k].slice(cut); }); }
        const now = new Date();
        const tStr = now.toLocaleTimeString("id-ID", { hour: "2-digit", minute: "2-digit", second: "2-digit" }) + "." + String(now.getMilliseconds()).padStart(3, "0");
        const mA = d.measure && d.measure.active;
        const dLine = `<span class="tm">${tStr}</span> <span class="tk">N:</span><span class="tv">${nh3.toFixed(4)}</span> <span class="tk">C:</span><span class="tv">${co2.toFixed(1)}</span> <span class="tk">Co:</span><span class="tv">${co.toFixed(4)}</span> <span class="tk">A:</span><span class="tv">${alc.toFixed(4)}</span> <span class="tk">R:</span><span class="tv">${ratio.toFixed(5)}</span> <span class="ts">|T:</span><span class="tv">${temp.toFixed(1)}</span> <span class="ts">H:</span><span class="tv">${humi.toFixed(1)}</span> <span class="ts">|dN:</span><span class="tv">${(delta.nh3 || 0).toFixed(4)}</span> <span class="ts">|ADC:</span><span class="tv">${adc.toFixed(0)}</span> <span class="ts">|Vo:</span><span class="tv">${vout.toFixed(4)}V</span> <span class="ts">|Rs:</span><span class="tv">${rs.toFixed(4)}k</span> <span class="${mA ? "te" : "tp"}">${mA ? "MEAS" : "IDLE"}</span>`;
        const dPlain = `N:${nh3.toFixed(4)} C:${co2.toFixed(1)} Co:${co.toFixed(4)} A:${alc.toFixed(4)} R:${ratio.toFixed(5)}|T:${temp.toFixed(1)} H:${humi.toFixed(1)}|dN:${(delta.nh3 || 0).toFixed(4)}|ADC:${adc.toFixed(0)}|Vo:${vout.toFixed(4)}V|Rs:${rs.toFixed(4)}k|${mA ? "MEAS" : "IDLE"}`;
        debugLogRef.current.push({ t: tStr, m: dPlain });
        if (debugLogRef.current.length > 2000) debugLogRef.current = debugLogRef.current.slice(-2000);
        termKeyRef.current += 1;
        setTermLines(prev => { const next = [...prev, { html: dLine, key: termKeyRef.current }]; if (next.length > 100) next.shift(); return next; });
        if (d.measure && !d.measure.active && isMeasuring) { setIsMeasuring(false); saveHistory(); setAiText(genSummary()); }
      } catch (e) {
        errs++;
        if (errs >= 3) { setConnected(false); setStatusText(`Reconnecting... (${errs})`); }
        retryDelayRef.current = Math.min(500 * Math.pow(1.5, errs), 5000);
      }
      timer = setTimeout(fetchData, Math.max(retryDelayRef.current, 1000));
    }
    timer = setTimeout(fetchData, 500);
    return () => { active = false; clearTimeout(timer); };
  }, [dataUrl, isMeasuring, gasVisible, connected, rebuildChart, demoMode]);

  useEffect(() => {
    const iv = setInterval(() => {
      if (!isMeasuring) return;
      const el = Math.floor((Date.now() - measStartRef.current) / 1000);
      const m = Math.floor(el / 60), s = el % 60;
      const tot = duration > 0 ? "/" + Math.floor(duration / 60) + ":" + String(duration % 60).padStart(2, "0") : "/∞";
      setElapsed(String(m).padStart(2, "0") + ":" + String(s).padStart(2, "0") + tot);
    }, 200);
    return () => clearInterval(iv);
  }, [isMeasuring, duration]);

  function saveHistory() {
    const log = dataLogRef.current; if (log.ts.length === 0) return;
    const elSec = Math.floor((Date.now() - measStartRef.current) / 1000);
    const gases: GasKey[] = GAS_KEYS.filter(g => statRef.current[g].n > 0); if (gases.length === 0) gases.push("nh3");
    const session = { id: generateSessionId(), startTime: new Date(measStartRef.current).toISOString(), endTime: new Date().toISOString(), durationSec: elSec, gases, primaryGas: gases[0] as GasKey, data: JSON.parse(JSON.stringify(log)), debugLog: [...debugLogRef.current], stats: JSON.parse(JSON.stringify(statRef.current)) };
    setHistory(addSessionToHistory(session as any));
  }

  function genSummary(): string {
    const log = dataLogRef.current; if (log.nh3.length < 2) return "Insufficient data for analysis.";
    const n = log.nh3.length, lN = log.nh3[n - 1], fN = log.nh3[0], dN = lN - fN;
    const pk = Math.max(...log.nh3), mn = Math.min(...log.nh3), mean = log.nh3.reduce((a, b) => a + b, 0) / n;
    const eff = pk > 0 ? ((pk - mn) / pk) * 100 : 0;
    let t = `<b>Summary:</b> ${n} samples, ~${Math.round(n * 0.5)}s elapsed.<br><br><b>NH₃:</b> ${fN.toFixed(4)} → ${lN.toFixed(4)} ppm. `;
    if (dN > 0.01) t += `<span style="color:#10b981">▲ +${dN.toFixed(4)} ppm RISING.</span>`;
    else if (dN < -0.01) t += `<span style="color:#06b6d4">▼ ${dN.toFixed(4)} ppm ABSORPTION.</span>`;
    else t += `<span style="color:#f59e0b">Stable.</span>`;
    t += `<br>Peak: ${pk.toFixed(4)} | Min: ${mn.toFixed(4)} | Mean: ${mean.toFixed(4)} | Eff: ${eff.toFixed(1)}%`;
    t += `<br><br><i style="color:#8b5cf6">Measurement saved to history. Click "AI Analysis" below to generate 6 detailed JPG images.</i>`;
    return t;
  }

  async function handleStart() {
    await sendControl("start", { duration });
    dataLogRef.current = emptyMeasurementData(); debugLogRef.current = [];
    statRef.current = { nh3: emptyStats(), co2: emptyStats(), co: emptyStats(), alcohol: emptyStats() };
    setStatsDisplay({ ...statRef.current });
    setTermLines([{ html: '<span class="tm">[MEASUREMENT STARTED] Logging data...</span>', key: 0 }]);
    setIsMeasuring(true); measStartRef.current = Date.now(); setAiText("Measurement in progress...");
  }
  async function handleStop() { await sendControl("stop"); setIsMeasuring(false); saveHistory(); setAiText(genSummary()); }
  async function handleReset() {
    await sendControl("reset"); setIsMeasuring(false);
    dataLogRef.current = emptyMeasurementData(); debugLogRef.current = [];
    statRef.current = { nh3: emptyStats(), co2: emptyStats(), co: emptyStats(), alcohol: emptyStats() };
    setStatsDisplay({ ...statRef.current });
    setTermLines([{ html: '<span class="tm">[RESET] Logs cleared.</span>', key: 0 }]);
    const c = chartRef.current; if (c) { c.data.labels = []; c.data.datasets.forEach(ds => ds.data = []); c.update(); }
    setElapsed("00:00"); setAiText("Waiting for measurement data...");
  }

  function exportCSV() {
    const log = dataLogRef.current; if (!log.ts.length) { alert("No data! Start measurement first."); return; }
    const stats = computeAllStats(log);
    const session = { id: "live_" + Date.now(), startTime: log.ts[0], endTime: log.ts[log.ts.length - 1], durationSec: Math.floor(log.ts.length * 0.5), gases: GAS_KEYS, primaryGas: "nh3" as GasKey, data: JSON.parse(JSON.stringify(log)), debugLog: [...debugLogRef.current], stats };
    downloadFile(generateSensorCSV(session as any), `Aerometer_Data_${Date.now()}.csv`, "text/csv;charset=utf-8");
  }
  function exportDebug() {
    const log = dataLogRef.current; if (!log.ts.length) { alert("No debug data yet!"); return; }
    const stats = computeAllStats(log);
    const session = { id: "live_" + Date.now(), startTime: log.ts[0], endTime: log.ts[log.ts.length - 1], durationSec: Math.floor(log.ts.length * 0.5), gases: GAS_KEYS, primaryGas: "nh3" as GasKey, data: JSON.parse(JSON.stringify(log)), debugLog: [...debugLogRef.current], stats };
    downloadFile(generateDebugCSV(session as any), `Aerometer_Debug_${Date.now()}.csv`, "text/csv;charset=utf-8");
  }
  function exportPNG() {
    const log = dataLogRef.current; if (!log.ts.length) { alert("No data to export!"); return; }
    try { downloadBlob(renderFullChartPNG(log, "nh3", "Current Measurement"), `Aerometer_Chart_${Date.now()}.png`); }
    catch (e) { alert("PNG export failed: " + (e as Error).message); }
  }

  const buzzer = (m: number) => sendControl("buzzer", { mode: m });
  const oled = (m: number) => sendControl("oled", { mode: m });
  const applyCustomDur = () => { const v = parseInt(customDur), u = parseInt(customUnit); if (v > 0) setDuration(v * u); };
  const titleSpans = "AEROMETER MGA".split("").map((c, i) => ({ c, d: i * 0.12 }));

  return (
    <div className="aero-body">
      <div className="aero-et">
        <button className="aero-eb" onClick={() => setEcoOpen(!ecoOpen)}>{ecoOpen ? "◀" : "▶"}</button>
        {ecoOpen && <div className="aero-ep"><div style={{ fontWeight: 700, color: "#10b981", marginBottom: 4 }}>ECOFLAR Research</div><div style={{ color: "var(--t2)" }}>Cat Litter Odor Absorption<br />Efficiency Study</div><div style={{ marginTop: 4, color: "var(--t2)", fontSize: ".9em" }}>KIR SMAN 1 Plampang</div></div>}
      </div>
      <header className="aero-hd">
        <div className="aero-tw">
          <div className="aero-ta">{titleSpans.map((s, i) => <span key={i} style={{ ["--d" as string]: s.d + "s" }}>{s.c === " " ? "\u00A0" : s.c}</span>)}</div>
          <div className="aero-st">Multi-Gas Analyzer • KIR SMAN 1 Plampang</div>
        </div>
        <div className="aero-cn">
          <span className={`aero-dt ${connected ? "on" : ""}`} />
          <span>{statusText}</span>
          <div className={`aero-mode-toggle ${demoMode ? "demo" : "real"}`} onClick={() => setDemoMode(!demoMode)} role="button" tabIndex={0}>
            <span className={`aero-mode-dot ${demoMode ? "demo" : "real"}`} />
            <span className="aero-mode-label" style={{ color: demoMode ? "#f59e0b" : "#10b981" }}>{demoMode ? "DEMO MODE" : "REAL ESP32"}</span>
          </div>
          {!demoMode && <><span style={{ fontSize: ".8em" }}>IP:</span><input className="aero-ip" value={ipAddress} onChange={e => setIpAddress(e.target.value)} placeholder="172.20.10.2" /></>}
          <span style={{ color: "var(--t2)", fontSize: ".7em", fontFamily: "Inter" }}>{lastUpdate}</span>
        </div>
      </header>
      {demoMode ? (
        <div className="aero-demo-banner"><span className="aero-demo-icon">⚠</span><span>DEMO MODE AKTIF — Data simulasi, bukan sensor nyata. Klik "DEMO MODE" untuk beralih.</span><span className="aero-demo-icon">⚠</span></div>
      ) : (
        <div className="aero-real-banner"><span>✓</span><span>REAL ESP32 MODE — Terhubung ke sensor MQ-135 nyata di {ipAddress}. Buzzer & OLED aktif.</span></div>
      )}
      <div className="aero-ly">
        <aside className="aero-sb">
          <div className="aero-cd2"><h3>⚙ Gas Selection (NH3-Only)</h3><div className="aero-cg">
            {([["nh3","var(--gN)","NH₃ Ammonia",true],["co2","var(--gC)","CO₂",false],["co","var(--gCo)","CO",false],["alcohol","var(--gA)","Alcohol",false],["temp","var(--gT)","Temperature",true],["humi","var(--gH)","Humidity",true]] as const).map(([key,color,label,enabled]) => (
              <label key={key} style={{ opacity: enabled ? 1 : 0.4, cursor: enabled ? "pointer" : "not-allowed" }}>
                <input type="checkbox" checked={enabled ? gasVisible[key as keyof typeof gasVisible] : false} disabled={!enabled} onChange={e => enabled && setGasVisible({ ...gasVisible, [key]: e.target.checked })} />
                <span className="aero-gd" style={{ background: color }} />{label}
              </label>
            ))}
          </div></div>
          <div className="aero-cd2"><h3>⏱ Duration</h3><div className="aero-dg">
            {[[60,"1m"],[300,"5m"],[600,"10m"],[900,"15m"],[1800,"30m"],[2700,"45m"],[3600,"1h"],[0,"∞"]].map(([d,label]) => <button key={d} className={`aero-db ${duration === d ? "ac" : ""}`} onClick={() => setDuration(d as number)}>{label}</button>)}
          </div><div className="aero-cdu"><input type="number" value={customDur} onChange={e => setCustomDur(e.target.value)} placeholder="Custom" min={1} /><select value={customUnit} onChange={e => setCustomUnit(e.target.value)}><option value="1">sec</option><option value="60">min</option><option value="3600">hr</option></select><button className="aero-bb" onClick={applyCustomDur}>Set</button></div></div>
          <div className="aero-cd2"><h3>▶ Control</h3><button className="aero-bt aero-bg3" onClick={handleStart} disabled={isMeasuring}>▶ START</button><button className="aero-bt aero-bs3" onClick={handleStop} disabled={!isMeasuring}>■ STOP</button><button className="aero-bt aero-br3" onClick={handleReset}>↻ Reset</button></div>
          <div className="aero-cd2"><h3>🔔 Buzzer</h3><div className="aero-bp2">{[[0,"Off"],[2,"Beep"],[3,"Siren"],[8,"Birthday"],[9,"DoReMi"],[10,"Imperial"],[11,"Drone↑"],[12,"Hover"],[13,"Laser"],[14,"R2D2"],[15,"Connect"]].map(([m,label]) => <button key={m} className="aero-bb" onClick={() => buzzer(m as number)}>{label}</button>)}</div></div>
          <div className="aero-cd2"><h3>💻 OLED Anim</h3><div className="aero-bp2">{[[0,"Data"],[1,"Ball"],[2,"Scroll"],[3,"Heart"],[4,"Wave"],[5,"Matrix"],[6,"Spectrum"],[7,"Particles"],[8,"Clock"],[9,"Face"],[10,"Auto"]].map(([m,label]) => <button key={m} className="aero-bb" onClick={() => oled(m as number)}>{label}</button>)}</div></div>
          <div className="aero-cd2"><h3>Timer</h3><div className="aero-tb"><TimerSVG elapsed={elapsed} /><div className="aero-td2" dangerouslySetInnerHTML={{ __html: elapsed.split("/")[0] + (elapsed.includes("/") ? `<small>elapsed ${elapsed.slice(elapsed.indexOf("/"))}</small>` : "<small>elapsed / total</small>") }} /></div></div>
          <div className="aero-cd2"><h3>📊 Values</h3><div className="aero-vg">
            <div className="aero-vi" style={{ borderColor: "var(--gN)" }}><div className="lb">NH₃ ppm</div><div className="nm">{values.nh3.toFixed(4)}</div></div>
            <div className="aero-vi" style={{ borderColor: "var(--gC)" }}><div className="lb">CO₂ ppm</div><div className="nm">{values.co2.toFixed(1)}</div></div>
            <div className="aero-vi" style={{ borderColor: "var(--gCo)" }}><div className="lb">CO ppm</div><div className="nm">{values.co.toFixed(4)}</div></div>
            <div className="aero-vi" style={{ borderColor: "var(--gA)" }}><div className="lb">Alc ppm</div><div className="nm">{values.alcohol.toFixed(4)}</div></div>
            <div className="aero-vi" style={{ borderColor: "var(--gT)" }}><div className="lb">Temp °C</div><div className="nm">{values.temp.toFixed(2)}</div></div>
            <div className="aero-vi" style={{ borderColor: "var(--gH)" }}><div className="lb">RH %</div><div className="nm">{values.humi.toFixed(2)}</div></div>
          </div><div style={{ marginTop: 6, fontSize: ".72em" }}><div style={{ display: "flex", justifyContent: "space-between" }}><span>ΔNH₃:</span><span style={{ color: "var(--gN)", fontFamily: "Inter" }}>{values.dN.toFixed(4)}</span></div><div style={{ display: "flex", justifyContent: "space-between" }}><span>ΔCO₂:</span><span style={{ color: "var(--gC)", fontFamily: "Inter" }}>{values.dC.toFixed(2)}</span></div><div style={{ display: "flex", justifyContent: "space-between" }}><span>Rs/R0:</span><span style={{ fontFamily: "Inter" }}>{values.vR.toFixed(5)}</span></div></div></div>
        </aside>
        <main className="aero-mn">
          <div className="aero-cw"><canvas ref={chartCanvasRef} id="mCh" /></div>
          <div style={{ display: "flex", gap: "8px", flexWrap: "wrap", alignItems: "center", padding: "6px 10px", background: "var(--cd)", border: "1px solid var(--bd)", borderRadius: "8px", fontSize: ".76em" }}>
            <span style={{ color: "var(--t2)" }}>📊 Chart:</span>
            <label style={{ display: "flex", alignItems: "center", gap: 4, cursor: "pointer", color: smoothing ? "var(--ac)" : "var(--t2)" }}><input type="checkbox" checked={smoothing} onChange={e => setSmoothing(e.target.checked)} style={{ accentColor: "var(--ac)", width: 13, height: 13 }} />EMA Smoothing</label>
            {smoothing && <label style={{ display: "flex", alignItems: "center", gap: 4, color: "var(--t2)" }}>α={smoothingAlpha.toFixed(2)}<input type="range" min="0.05" max="0.8" step="0.05" value={smoothingAlpha} onChange={e => setSmoothingAlpha(parseFloat(e.target.value))} style={{ width: 80, accentColor: "var(--ac)" }} /></label>}
            <span style={{ color: "var(--t2)", marginLeft: "auto" }}>📉 Auto-downsampled · Anti-auto-scale · Full data saved for CSV/PNG</span>
          </div>
          <div className="aero-br2"><button className="aero-bm aero-bc3" onClick={exportCSV}>📥 Export CSV</button><button className="aero-bm aero-bp3" onClick={exportPNG}>📷 Export PNG</button><button className="aero-bm aero-bd3" onClick={exportDebug}>📄 Debug CSV</button></div>
          <div className="aero-sg">{GAS_KEYS.map(gas => { const s = statsDisplay[gas]; const cfg = GAS_CONFIG[gas]; const mean = s.n > 0 ? s.mean : 0; const sd = s.n > 1 ? s.stdDev : 0; const dl = s.peak - (s.min === Infinity ? 0 : s.min); const ef = s.peak > 0 ? (dl / s.peak) * 100 : 0; const lv = s.n > 0 ? (dataLogRef.current[gas][s.n - 1] || 0) : 0; const tr = s.n > 1 ? lv - s.start : 0; const cv = mean > 0 ? (sd / mean) * 100 : 0; return (
            <div key={gas} className="aero-sc"><h4 style={{ color: cfg.color }}>{cfg.name}</h4>
              <div className="aero-sr"><span>Peak</span><span className="sv">{s.peak.toFixed(4)}</span></div><div className="aero-sr"><span>Min</span><span className="sv">{s.min === Infinity ? "—" : s.min.toFixed(4)}</span></div><div className="aero-sr"><span>Mean</span><span className="sv">{mean.toFixed(4)}</span></div><div className="aero-sr"><span>StdDev</span><span className="sv">{sd.toFixed(4)}</span></div><div className="aero-sr"><span>CV%</span><span className="sv">{cv.toFixed(2)}</span></div><div className="aero-sr"><span>Start</span><span className="sv">{s.start.toFixed(4)}</span></div><div className="aero-sr"><span>Now</span><span className="sv">{lv.toFixed(4)}</span></div><div className="aero-sr"><span>Delta</span><span className="sv">{dl.toFixed(4)}</span></div><div className="aero-sr"><span>Eff%</span><span className="sv">{ef.toFixed(1)}%</span></div><div className="aero-sr"><span>Trend</span><span className="sv" style={{ color: tr >= 0 ? "#10b981" : "#ef4444" }}>{tr >= 0 ? "+" : ""}{tr.toFixed(4)}</span></div>
            </div>); })}</div>
          <div className="aero-ab"><h3>🤖 AI Analysis</h3><div dangerouslySetInnerHTML={{ __html: aiText }} style={{ color: "var(--t2)" }} /></div>
          <div className="aero-cd2"><h3>🖥 Serial Monitor</h3><div className="aero-term">{termLines.map(line => <div key={line.key} dangerouslySetInnerHTML={{ __html: line.html }} />)}</div></div>
          <HistorySection history={history as any} setHistory={setHistory} />
        </main>
      </div>
    </div>
  );
}

function TimerSVG({ elapsed }: { elapsed: string }) {
  const [m, s] = elapsed.split("/")[0].split(":").map(x => parseInt(x) || 0);
  const el = m * 60 + s; const sa = (el % 60) * 6, ma = (el / 60 % 60) * 6, ha = (el / 3600 % 12) * 30;
  const xy = (d: number, l: number): [number, number] => { const r = (d * Math.PI) / 180; return [25 + Math.sin(r) * l, 25 - Math.cos(r) * l]; };
  const [x2s, y2s] = xy(sa, 19), [x2m, y2m] = xy(ma, 17), [x2h, y2h] = xy(ha, 13);
  return <svg width={52} height={52} viewBox="0 0 50 50"><circle cx={25} cy={25} r={22} fill="none" stroke="#1d3557" strokeWidth={2} /><line x1={25} y1={25} x2={x2h} y2={y2h} stroke="#4fc3f7" strokeWidth={2} strokeLinecap="round" /><line x1={25} y1={25} x2={x2m} y2={y2m} stroke="#10b981" strokeWidth={1.5} strokeLinecap="round" /><line x1={25} y1={25} x2={x2s} y2={y2s} stroke="#ef4444" strokeWidth={0.8} strokeLinecap="round" /></svg>;
}
