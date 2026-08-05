"use client";

import { useState, useEffect } from "react";
import {
  MeasurementSession,
  AIAnalysisResult,
  GAS_CONFIG,
  GAS_KEYS,
  GasKey,
} from "@/lib/aero-types";
import {
  generateSensorCSV,
  generateDebugCSV,
  downloadFile,
  downloadBlob,
} from "@/lib/aero-csv";
import { computeAllStats } from "@/lib/aero-stats";
import { updateSessionInHistory } from "@/lib/aero-history";
import { generateAllImages } from "@/lib/aero-images";

interface Props {
  history: MeasurementSession[];
  setHistory: (h: MeasurementSession[]) => void;
}

export default function HistorySection({ history, setHistory }: Props) {
  const [analyzingId, setAnalyzingId] = useState<string | null>(null);
  const [errorId, setErrorId] = useState<string | null>(null);

  async function handleAIAnalysis(session: MeasurementSession) {
    setAnalyzingId(session.id);
    setErrorId(null);
    try {
      // Recompute stats to ensure freshness
      const freshStats = computeAllStats(session.data);
      const enriched: MeasurementSession = {
        ...session,
        stats: freshStats,
      };
      const res = await fetch("/api/ai-analysis", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ session: enriched }),
      });
      const json = await res.json();
      if (!res.ok || !json.analysis) {
        throw new Error(json.error || "AI analysis failed");
      }
      const analysis = json.analysis as AIAnalysisResult;
      const updated: MeasurementSession = {
        ...enriched,
        aiAnalysis: analysis,
      };
      const newHistory = updateSessionInHistory(updated);
      setHistory([...newHistory]);
    } catch (e) {
      console.error(e);
      setErrorId(session.id);
    } finally {
      setAnalyzingId(null);
    }
  }

  function handleDownloadCSV(session: MeasurementSession) {
    const csv = generateSensorCSV(session);
    const fname = `Aerometer_${GAS_CONFIG[session.primaryGas].name}_${session.id}.csv`;
    downloadFile(csv, fname, "text/csv;charset=utf-8");
  }

  function handleDownloadDebug(session: MeasurementSession) {
    const csv = generateDebugCSV(session);
    const fname = `Aerometer_Debug_${GAS_CONFIG[session.primaryGas].name}_${session.id}.csv`;
    downloadFile(csv, fname, "text/csv;charset=utf-8");
  }

  function handleDownloadChartPNG(session: MeasurementSession) {
    // Generate a real-time chart PNG from the session data using an offscreen canvas
    const blob = generateChartPNG(session);
    const fname = `Aerometer_Chart_${GAS_CONFIG[session.primaryGas].name}_${session.id}.png`;
    downloadBlob(blob, fname);
  }

  function handleDownloadAIImage(
    session: MeasurementSession,
    imgIndex: number
  ) {
    if (!session.aiAnalysis) return;
    const results = generateAllImages(session, {
      images: session.aiAnalysis.images,
      overallSummary: session.aiAnalysis.overallSummary,
      keyFindings: session.aiAnalysis.keyFindings,
    });
    const img = results[imgIndex];
    if (!img) return;
    const fname = `Aerometer_${GAS_CONFIG[session.primaryGas].name}_${session.id}_${img.name}.jpg`;
    downloadBlob(img.blob, fname);
  }

  async function handleDownloadAllAI(session: MeasurementSession) {
    if (!session.aiAnalysis) return;
    // Bundle all 6 images into a single ZIP to avoid browser multiple-download blocking
    const JSZip = (await import("jszip")).default;
    const results = generateAllImages(session, {
      images: session.aiAnalysis.images,
      overallSummary: session.aiAnalysis.overallSummary,
      keyFindings: session.aiAnalysis.keyFindings,
    });
    const zip = new JSZip();
    const gasName = GAS_CONFIG[session.primaryGas].name;
    const folderName = `Aerometer_${gasName}_${session.id}`;
    results.forEach((img) => {
      zip.file(`${folderName}/${img.name}.jpg`, img.blob);
    });
    // Add a README with the AI summary
    const readme = `AEROMETER MGA - AI Analysis Report\n` +
      `Session: ${session.id}\n` +
      `Gas: ${gasName}\n` +
      `Duration: ${session.durationSec}s\n` +
      `Samples: ${session.data.ts.length}\n` +
      `Generated: ${new Date().toISOString()}\n\n` +
      `=== EXECUTIVE SUMMARY ===\n${session.aiAnalysis.overallSummary}\n\n` +
      `=== KEY FINDINGS ===\n` +
      session.aiAnalysis.keyFindings.map((f, i) => `${i + 1}. ${f}`).join("\n") +
      `\n\n=== IMAGE INDEX ===\n` +
      results.map((r, i) => `${i + 1}. ${r.name} - ${r.title}`).join("\n");
    zip.file(`${folderName}/README.txt`, readme);
    const blob = await zip.generateAsync({ type: "blob" });
    const fname = `Aerometer_${gasName}_${session.id}_AI_Analysis_6Images.zip`;
    downloadBlob(blob, fname);
  }

  if (history.length === 0) {
    return (
      <div
        className="aero-cd2"
        style={{ textAlign: "center", padding: "24px" }}
      >
        <h3>History Pengukuran</h3>
        <p style={{ color: "var(--t2)", fontSize: ".82em", marginTop: "8px" }}>
          Belum ada riwayat pengukuran. Mulai pengukuran, lalu tekan STOP untuk
          menyimpan. Maksimal 5 percobaan tersimpan (FIFO).
        </p>
      </div>
    );
  }

  return (
    <div className="aero-cd2">
      <h3>History Pengukuran (Max 5 - FIFO)</h3>
      <div className="aero-hist">
        {history.map((session, idx) => {
          const gasName = GAS_CONFIG[session.primaryGas].name;
          const start = new Date(session.startTime);
          const dateStr = start.toLocaleString("id-ID", {
            day: "2-digit",
            month: "short",
            hour: "2-digit",
            minute: "2-digit",
          });
          const s = session.stats[session.primaryGas];
          const isAnalyzing = analyzingId === session.id;
          const hasError = errorId === session.id;
          const num = history.length - idx;
          return (
            <div
              key={session.id}
              className={`aero-hist-card ${session.aiAnalysis ? "ai-active" : ""}`}
            >
              <div className="aero-hist-head">
                <div>
                  <div className="aero-hist-title">
                    Percobaan #{num} — {gasName}
                  </div>
                  <div className="aero-hist-meta">
                    {dateStr} · {session.durationSec}s · {session.data.ts.length}{" "}
                    samples · Primary: {gasName}
                  </div>
                </div>
                <div className="aero-hist-btns">
                  <button
                    className="aero-bb"
                    onClick={() => handleDownloadCSV(session)}
                  >
                    📥 CSV Sensor
                  </button>
                  <button
                    className="aero-bb"
                    onClick={() => handleDownloadDebug(session)}
                  >
                    📄 CSV Debug
                  </button>
                  <button
                    className="aero-bb"
                    onClick={() => handleDownloadChartPNG(session)}
                  >
                    📷 Chart PNG
                  </button>
                  <button
                    className="aero-bb"
                    style={{ background: "#7c4dff", color: "#fff" }}
                    onClick={() => handleAIAnalysis(session)}
                    disabled={isAnalyzing}
                  >
                    {isAnalyzing
                      ? "⏳ AI Analyzing..."
                      : session.aiAnalysis
                        ? "🔄 Re-analyze AI"
                        : "🧠 AI Analysis (6 Images)"}
                  </button>
                </div>
              </div>

              <div className="aero-hist-stats">
                <div className="aero-hist-stat">
                  <div className="l">Peak</div>
                  <div className="v" style={{ color: "var(--gn)" }}>
                    {s.peak.toFixed(4)}
                  </div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">Min</div>
                  <div className="v" style={{ color: "var(--rd)" }}>
                    {(s.min === Infinity ? 0 : s.min).toFixed(4)}
                  </div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">Mean</div>
                  <div className="v">{s.mean.toFixed(4)}</div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">StdDev</div>
                  <div className="v">{s.stdDev.toFixed(4)}</div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">CV%</div>
                  <div className="v">{s.cv.toFixed(2)}%</div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">Delta</div>
                  <div className="v" style={{ color: "var(--ac)" }}>
                    {s.delta.toFixed(4)}
                  </div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">Eff%</div>
                  <div className="v" style={{ color: "var(--gn)" }}>
                    {s.eff.toFixed(1)}%
                  </div>
                </div>
                <div className="aero-hist-stat">
                  <div className="l">Trend</div>
                  <div
                    className="v"
                    style={{ color: s.trend >= 0 ? "var(--gn)" : "var(--rd)" }}
                  >
                    {s.trend >= 0 ? "+" : ""}
                    {s.trend.toFixed(4)}
                  </div>
                </div>
              </div>

              {hasError && (
                <div
                  style={{
                    color: "var(--rd)",
                    fontSize: ".76em",
                    padding: "6px 0",
                  }}
                >
                  ⚠ AI analysis failed. Check connection and retry. (Mock data
                  works for testing.)
                </div>
              )}

              {session.aiAnalysis && (
                <div>
                  <div
                    style={{
                      background: "var(--c2)",
                      padding: "10px",
                      borderRadius: "6px",
                      fontSize: ".78em",
                      lineHeight: 1.6,
                      marginBottom: "8px",
                      borderLeft: "3px solid #7c4dff",
                    }}
                  >
                    <div
                      style={{
                        color: "#7c4dff",
                        fontWeight: 700,
                        marginBottom: "4px",
                      }}
                    >
                      🧠 AI EXECUTIVE SUMMARY
                    </div>
                    {session.aiAnalysis.overallSummary}
                  </div>

                  <div
                    style={{
                      display: "flex",
                      justifyContent: "space-between",
                      alignItems: "center",
                      marginBottom: "6px",
                    }}
                  >
                    <strong style={{ color: "var(--ac)", fontSize: ".8em" }}>
                      6 Analysis Images (JPG)
                    </strong>
                    <button
                      className="aero-bb"
                      style={{ background: "#7c4dff", color: "#fff" }}
                      onClick={() => handleDownloadAllAI(session)}
                    >
                      📦 Download All 6
                    </button>
                  </div>

                  <div className="aero-ai-grid">
                    {session.aiAnalysis.images.map((img, i) => (
                      <AIImageCard
                        key={i}
                        session={session}
                        imgIndex={i}
                        img={img}
                        onDownload={() => handleDownloadAIImage(session, i)}
                      />
                    ))}
                  </div>

                  {session.aiAnalysis.keyFindings.length > 0 && (
                    <div
                      style={{
                        marginTop: "10px",
                        fontSize: ".76em",
                        padding: "8px",
                        background: "var(--c2)",
                        borderRadius: "6px",
                      }}
                    >
                      <div
                        style={{
                          color: "var(--ac)",
                          fontWeight: 700,
                          marginBottom: "4px",
                        }}
                      >
                        🔑 KEY FINDINGS
                      </div>
                      <ul style={{ paddingLeft: "18px", color: "var(--tx)" }}>
                        {session.aiAnalysis.keyFindings.map((f, i) => (
                          <li key={i} style={{ marginBottom: "2px" }}>
                            {f}
                          </li>
                        ))}
                      </ul>
                    </div>
                  )}
                </div>
              )}
            </div>
          );
        })}
      </div>
    </div>
  );
}

// AI Image card with auto-preview generation on mount
function AIImageCard({
  session,
  imgIndex,
  img,
  onDownload,
}: {
  session: MeasurementSession;
  imgIndex: number;
  img: { title: string; caption: string; formula: string; insight: string };
  onDownload: () => void;
}) {
  const [preview, setPreview] = useState<string | null>(null);
  const [generating, setGenerating] = useState(false);

  // Auto-generate preview on mount (staggered to avoid blocking)
  useEffect(() => {
    let cancelled = false;
    setGenerating(true);
    const timer = setTimeout(() => {
      try {
        const results = generateAllImages(session, {
          images: session.aiAnalysis!.images,
          overallSummary: session.aiAnalysis!.overallSummary,
          keyFindings: session.aiAnalysis!.keyFindings,
        });
        const blob = results[imgIndex]?.blob;
        if (blob && !cancelled) {
          const url = URL.createObjectURL(blob);
          setPreview(url);
        }
      } catch (e) {
        console.error("Failed to generate preview for image", imgIndex, e);
      } finally {
        if (!cancelled) setGenerating(false);
      }
    }, imgIndex * 150 + 50);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [session, imgIndex]);

  return (
    <div className="aero-ai-img-card">
      <div
        style={{
          position: "relative",
          minHeight: "120px",
          background: "#0a0a1f",
        }}
      >
        {preview ? (
          <img src={preview} alt={img.title} />
        ) : (
          <div
            style={{
              padding: "30px",
              textAlign: "center",
              color: "var(--t2)",
              fontSize: ".7em",
            }}
          >
            <div className="aero-spinner" style={{ margin: "0 auto 8px" }} />
            Rendering image {imgIndex + 1}...
          </div>
        )}
      </div>
      <div
        style={{ padding: "6px 8px", fontSize: ".68em", color: "var(--t2)" }}
      >
        <div style={{ color: "var(--ac)", fontWeight: 700, fontSize: "1.05em" }}>
          {imgIndex + 1}. {img.title}
        </div>
        <div style={{ marginTop: "2px" }}>{img.caption}</div>
        {img.formula && (
          <div
            style={{
              marginTop: "2px",
              color: "var(--yw)",
              fontFamily: "var(--font-jetbrains), monospace",
            }}
          >
            {img.formula}
          </div>
        )}
      </div>
      <div className="aero-ai-img-foot">
        <span className="aero-ai-img-title">Image {imgIndex + 1}/6</span>
        <button className="aero-ai-img-dl" onClick={onDownload}>
          ⬇ Download JPG
        </button>
      </div>
    </div>
  );
}

// Generate a chart PNG from session data (offscreen canvas)
function generateChartPNG(session: MeasurementSession): Blob {
  const canvas = document.createElement("canvas");
  canvas.width = 1280;
  canvas.height = 720;
  const ctx = canvas.getContext("2d")!;
  const primary = session.primaryGas;
  const gasColor = GAS_CONFIG[primary].color;
  const data = session.data[primary];
  const stats = session.stats[primary];

  // Background
  ctx.fillStyle = "#060d1f";
  ctx.fillRect(0, 0, 1280, 720);

  // Header
  ctx.fillStyle = "#0d1a35";
  ctx.fillRect(0, 0, 1280, 70);
  ctx.fillStyle = "#4fc3f7";
  ctx.font = "bold 24px 'Orbitron', monospace";
  ctx.fillText("AEROMETER MGA - Real-time Graph", 24, 34);
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "13px 'Inter', sans-serif";
  ctx.fillText(
    `${GAS_CONFIG[primary].name} | ${new Date(session.startTime).toLocaleString("id-ID")} | ${session.durationSec}s`,
    24,
    56
  );

  if (data.length === 0) {
    ctx.fillStyle = "#8fa3b8";
    ctx.font = "18px 'Inter', sans-serif";
    ctx.textAlign = "center";
    ctx.fillText("No data", 640, 360);
    return new Blob([dataURLToBytes(canvas.toDataURL("image/png"))], {
      type: "image/png",
    });
  }

  const cx = 80;
  const cy = 100;
  const cw = 1120;
  const ch = 540;

  ctx.fillStyle = "#0d1a35";
  ctx.fillRect(cx, cy, cw, ch);
  ctx.strokeStyle = "#1d3557";
  ctx.strokeRect(cx, cy, cw, ch);

  const maxV = stats.peak * 1.1 || 1;
  const minV = Math.max(0, (stats.min === Infinity ? 0 : stats.min) * 0.9);
  const range = maxV - minV || 1;

  // Grid
  ctx.strokeStyle = "#1a2a4a";
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "11px 'Orbitron', monospace";
  ctx.textAlign = "right";
  for (let i = 0; i <= 5; i++) {
    const y = cy + (ch / 5) * i;
    ctx.beginPath();
    ctx.moveTo(cx, y);
    ctx.lineTo(cx + cw, y);
    ctx.stroke();
    const val = maxV - (range / 5) * i;
    ctx.fillText(val.toFixed(3), cx - 6, y + 3);
  }

  // X labels
  ctx.textAlign = "center";
  const step = Math.max(1, Math.floor(data.length / 12));
  for (let i = 0; i < data.length; i += step) {
    const x = cx + (cw / (data.length - 1 || 1)) * i;
    const t = new Date(session.data.ts[i]).toLocaleTimeString("id-ID", {
      hour: "2-digit",
      minute: "2-digit",
      second: "2-digit",
    });
    ctx.fillText(t, x, cy + ch + 18);
  }

  // Data line + fill
  ctx.beginPath();
  for (let i = 0; i < data.length; i++) {
    const x = cx + (cw / (data.length - 1 || 1)) * i;
    const y = cy + ch - ((data[i] - minV) / range) * ch;
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.strokeStyle = gasColor;
  ctx.lineWidth = 2.5;
  ctx.stroke();
  ctx.lineTo(cx + cw, cy + ch);
  ctx.lineTo(cx, cy + ch);
  ctx.closePath();
  ctx.fillStyle = gasColor + "22";
  ctx.fill();

  // Mean line
  const meanY = cy + ch - ((stats.mean - minV) / range) * ch;
  ctx.strokeStyle = "#ffea00aa";
  ctx.setLineDash([6, 4]);
  ctx.beginPath();
  ctx.moveTo(cx, meanY);
  ctx.lineTo(cx + cw, meanY);
  ctx.stroke();
  ctx.setLineDash([]);

  // Peak / Min markers
  let pk = 0,
    mn = 0;
  for (let i = 1; i < data.length; i++) {
    if (data[i] > data[pk]) pk = i;
    if (data[i] < data[mn]) mn = i;
  }
  const px = cx + (cw / (data.length - 1 || 1)) * pk;
  const py = cy + ch - ((data[pk] - minV) / range) * ch;
  ctx.fillStyle = "#00e676";
  ctx.beginPath();
  ctx.arc(px, py, 6, 0, Math.PI * 2);
  ctx.fill();
  ctx.font = "bold 11px 'Orbitron', monospace";
  ctx.textAlign = "center";
  ctx.fillText(`PEAK ${data[pk].toFixed(4)}`, px, py - 12);

  const mx = cx + (cw / (data.length - 1 || 1)) * mn;
  const my = cy + ch - ((data[mn] - minV) / range) * ch;
  ctx.fillStyle = "#ff1744";
  ctx.beginPath();
  ctx.arc(mx, my, 6, 0, Math.PI * 2);
  ctx.fill();
  ctx.fillText(`MIN ${data[mn].toFixed(4)}`, mx, my + 22);

  // Axis labels
  ctx.fillStyle = "#8fa3b8";
  ctx.font = "12px 'Inter', sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(`${GAS_CONFIG[primary].name} (ppm)`, cx, cy - 8);
  ctx.textAlign = "center";
  ctx.fillText("Time (HH:MM:SS)", cx + cw / 2, cy + ch + 40);

  // Stats box
  ctx.fillStyle = "#112240";
  ctx.fillRect(cx + cw - 240, cy + 10, 230, 180);
  ctx.strokeStyle = "#1d3557";
  ctx.strokeRect(cx + cw - 240, cy + 10, 230, 180);
  ctx.fillStyle = "#4fc3f7";
  ctx.font = "bold 12px 'Inter', sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("STATISTICS", cx + cw - 230, cy + 30);
  const rows: [string, string][] = [
    ["Peak", stats.peak.toFixed(4)],
    ["Min", (stats.min === Infinity ? 0 : stats.min).toFixed(4)],
    ["Mean", stats.mean.toFixed(4)],
    ["StdDev", stats.stdDev.toFixed(4)],
    ["CV%", stats.cv.toFixed(2) + "%"],
    ["Eff%", stats.eff.toFixed(1) + "%"],
    ["Delta", stats.delta.toFixed(4)],
    ["Samples", String(stats.n)],
  ];
  rows.forEach((r, i) => {
    const yy = cy + 52 + i * 16;
    ctx.fillStyle = "#8fa3b8";
    ctx.font = "11px 'Inter', sans-serif";
    ctx.fillText(r[0], cx + cw - 230, yy);
    ctx.fillStyle = "#e8ecf1";
    ctx.font = "bold 11px 'Orbitron', monospace";
    ctx.textAlign = "right";
    ctx.fillText(r[1], cx + cw - 18, yy);
    ctx.textAlign = "left";
  });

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
