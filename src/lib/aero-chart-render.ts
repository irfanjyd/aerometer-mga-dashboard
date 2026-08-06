// Full-resolution chart PNG renderer (extracted to keep page.tsx small)
import { MeasurementData, GasKey, GAS_CONFIG } from "./aero-types";
import { computeAllStats } from "./aero-stats";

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
  ctx.fillStyle = "#0a0e1a";
  ctx.fillRect(0, 0, W, H);

  // Header
  ctx.fillStyle = "#111827";
  ctx.fillRect(0, 0, W, 80);
  ctx.fillStyle = "#10b981";
  ctx.font = "bold 26px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("AEROMETER MGA", 24, 36);
  ctx.fillStyle = "#9ca3af";
  ctx.font = "14px Arial, Helvetica, sans-serif";
  ctx.fillText(`Full-Resolution Real-time Graph — ${title} — ${gasName}`, 24, 60);

  ctx.fillStyle = "#e8ecf1";
  ctx.font = "12px Arial, Helvetica, sans-serif";
  ctx.textAlign = "right";
  ctx.fillText(`Samples: ${data.length}`, W - 24, 32);
  ctx.fillText(`Duration: ${Math.floor(data.length * 0.5)}s`, W - 24, 50);
  ctx.fillText(`Peak: ${stats.peak.toFixed(4)} | Min: ${stats.min === Infinity ? 0 : stats.min.toFixed(4)} | Mean: ${stats.mean.toFixed(4)}`, W - 24, 68);

  if (data.length === 0) {
    ctx.fillStyle = "#9ca3af";
    ctx.font = "18px Arial, Helvetica, sans-serif";
    ctx.textAlign = "center";
    ctx.fillText("No data", W / 2, H / 2);
    return new Blob([dataURLToBytes(canvas.toDataURL("image/png"))], { type: "image/png" });
  }

  const cx = 90;
  const cy = 120;
  const cw = W - 320;
  const ch = H - 220;

  ctx.fillStyle = "#111827";
  ctx.fillRect(cx, cy, cw, ch);
  ctx.strokeStyle = "#1f2937";
  ctx.lineWidth = 1;
  ctx.strokeRect(cx, cy, cw, ch);

  const maxV = stats.peak * 1.1 || 1;
  const minV = Math.max(0, (stats.min === Infinity ? 0 : stats.min) * 0.9);
  const range = maxV - minV || 1;

  // Grid
  ctx.strokeStyle = "#1a2a4a";
  ctx.fillStyle = "#6b7280";
  ctx.font = "11px Arial, Helvetica, sans-serif";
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

  // X labels
  ctx.fillStyle = "#6b7280";
  ctx.font = "11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "center";
  const xLabelCount = Math.min(12, data.length);
  for (let i = 0; i < xLabelCount; i++) {
    const idx = Math.floor((i / (xLabelCount - 1)) * (data.length - 1));
    const x = cx + (cw / (data.length - 1 || 1)) * idx;
    const elapsedSec = Math.floor(idx * 0.5);
    const m = Math.floor(elapsedSec / 60);
    const s = elapsedSec % 60;
    const label = m > 0 ? `${m}m${String(s).padStart(2, "0")}s` : `${s}s`;
    ctx.fillText(label, x, cy + ch + 18);
  }

  // Mean line
  const meanY = cy + ch - ((stats.mean - minV) / range) * ch;
  ctx.strokeStyle = "#f59e0baa";
  ctx.lineWidth = 1.5;
  ctx.setLineDash([8, 5]);
  ctx.beginPath();
  ctx.moveTo(cx, meanY);
  ctx.lineTo(cx + cw, meanY);
  ctx.stroke();
  ctx.setLineDash([]);
  ctx.fillStyle = "#f59e0b";
  ctx.font = "bold 11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(`Mean: ${stats.mean.toFixed(4)}`, cx + 8, meanY - 5);

  // Data line - ALL points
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

  // Peak/Min markers
  let peakIdx = 0, minIdx = 0;
  for (let i = 1; i < data.length; i++) {
    if (data[i] > data[peakIdx]) peakIdx = i;
    if (data[i] < data[minIdx]) minIdx = i;
  }
  const px = cx + (cw / (data.length - 1 || 1)) * peakIdx;
  const py = cy + ch - ((data[peakIdx] - minV) / range) * ch;
  ctx.fillStyle = "#10b981";
  ctx.beginPath();
  ctx.arc(px, py, 7, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = "#fff";
  ctx.lineWidth = 1.5;
  ctx.stroke();
  ctx.fillStyle = "#10b981";
  ctx.font = "bold 12px Arial, Helvetica, sans-serif";
  ctx.textAlign = "center";
  ctx.fillText(`PEAK ${data[peakIdx].toFixed(4)} @ ${(peakIdx * 0.5).toFixed(1)}s`, px, py - 14);

  const mx = cx + (cw / (data.length - 1 || 1)) * minIdx;
  const my = cy + ch - ((data[minIdx] - minV) / range) * ch;
  ctx.fillStyle = "#ef4444";
  ctx.beginPath();
  ctx.arc(mx, my, 7, 0, Math.PI * 2);
  ctx.fill();
  ctx.strokeStyle = "#fff";
  ctx.stroke();
  ctx.fillStyle = "#ef4444";
  ctx.font = "bold 12px Arial, Helvetica, sans-serif";
  ctx.fillText(`MIN ${data[minIdx].toFixed(4)} @ ${(minIdx * 0.5).toFixed(1)}s`, mx, my + 24);

  // Sharp transitions
  ctx.strokeStyle = "#06b6d4";
  ctx.lineWidth = 1.5;
  let riseCount = 0, dropCount = 0;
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
  ctx.fillStyle = "#6b7280";
  ctx.font = "13px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(`${gasName} (ppm)`, cx, cy - 8);
  ctx.textAlign = "center";
  ctx.fillText("Time elapsed", cx + cw / 2, cy + ch + 42);

  // Stats panel
  const px2 = cx + cw + 20;
  const py2 = cy;
  ctx.fillStyle = "#1a2332";
  ctx.fillRect(px2, py2, 280, ch);
  ctx.strokeStyle = "#1f2937";
  ctx.strokeRect(px2, py2, 280, ch);
  ctx.fillStyle = "#10b981";
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("STATISTICAL VALUES", px2 + 12, py2 + 24);

  const rows: [string, string, string][] = [
    ["Peak", stats.peak.toFixed(4), "#10b981"],
    ["Min", (stats.min === Infinity ? 0 : stats.min).toFixed(4), "#ef4444"],
    ["Mean", stats.mean.toFixed(4), "#f59e0b"],
    ["Std Dev", stats.stdDev.toFixed(4), "#06b6d4"],
    ["CV %", stats.cv.toFixed(2) + "%", "#8b5cf6"],
    ["Start", stats.start.toFixed(4), "#6b7280"],
    ["Now", stats.now.toFixed(4), "#e8ecf1"],
    ["Delta", stats.delta.toFixed(4), "#8b5cf6"],
    ["Eff %", stats.eff.toFixed(1) + "%", "#10b981"],
    ["Trend", (stats.trend >= 0 ? "+" : "") + stats.trend.toFixed(4), stats.trend >= 0 ? "#10b981" : "#ef4444"],
    ["Samples", String(stats.n), "#6b7280"],
    ["Rise pts", String(riseCount), "#06b6d4"],
    ["Drop pts", String(dropCount), "#06b6d4"],
  ];
  rows.forEach((r, i) => {
    const yy = py2 + 52 + i * 24;
    ctx.fillStyle = r[2];
    ctx.font = "12px Arial, Helvetica, sans-serif";
    ctx.fillText(r[0], px2 + 12, yy);
    ctx.fillStyle = "#e8ecf1";
    ctx.font = "bold 12px Arial, Helvetica, sans-serif";
    ctx.textAlign = "right";
    ctx.fillText(r[1], px2 + 268, yy);
    ctx.textAlign = "left";
  });

  // Footer
  ctx.fillStyle = "#111827";
  ctx.fillRect(0, H - 40, W, 40);
  ctx.fillStyle = "#6b7280";
  ctx.font = "11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("ECOFLAR Research - Cat Litter Odor Absorption Efficiency Study | KIR SMAN 1 Plampang", 24, H - 16);
  ctx.textAlign = "right";
  ctx.fillText(`Full Resolution — All ${data.length} data points rendered`, W - 24, H - 16);

  return new Blob([dataURLToBytes(canvas.toDataURL("image/png"))], { type: "image/png" });
}

function dataURLToBytes(dataUrl: string): Uint8Array {
  const base64 = dataUrl.split(",")[1];
  const bin = atob(base64);
  const len = bin.length;
  const bytes = new Uint8Array(len);
  for (let i = 0; i < len; i++) bytes[i] = bin.charCodeAt(i);
  return bytes;
}
