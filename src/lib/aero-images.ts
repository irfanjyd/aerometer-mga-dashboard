import {
  MeasurementSession,
  GasKey,
  GAS_CONFIG,
  GAS_KEYS,
  GasStats,
} from "./aero-types";
import { AIImageAnalysis } from "./aero-types";

const W = 1280;
const H = 900;

const COLORS = {
  bg: "#060d1f",
  panel: "#0d1a35",
  panel2: "#112240",
  border: "#1d3557",
  text: "#e8ecf1",
  text2: "#8fa3b8",
  accent: "#4fc3f7",
  nh3: "#00e676",
  co2: "#448aff",
  co: "#ffab00",
  alcohol: "#18ffff",
  temp: "#ff6d00",
  humi: "#aa00ff",
  green: "#00e676",
  yellow: "#ffea00",
  red: "#ff1744",
  purple: "#7c4dff",
};

function newCanvas(): [HTMLCanvasElement, CanvasRenderingContext2D] {
  const canvas = document.createElement("canvas");
  canvas.width = W;
  canvas.height = H;
  const ctx = canvas.getContext("2d")!;
  return [canvas, ctx];
}

function drawBase(
  ctx: CanvasRenderingContext2D,
  session: MeasurementSession,
  subtitle: string
) {
  // Background
  ctx.fillStyle = COLORS.bg;
  ctx.fillRect(0, 0, W, H);

  // Header bar
  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(0, 0, W, 80);
  ctx.strokeStyle = COLORS.border;
  ctx.lineWidth = 2;
  ctx.beginPath();
  ctx.moveTo(0, 80);
  ctx.lineTo(W, 80);
  ctx.stroke();

  // Title
  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 28px 'Times New Roman', Times, serif";
  ctx.textAlign = "left";
  ctx.fillText("AEROMETER MGA", 24, 38);

  ctx.fillStyle = COLORS.text2;
  ctx.font = "16px Arial, Helvetica, sans-serif";
  ctx.fillText(subtitle, 24, 62);

  // Session info on right
  ctx.fillStyle = COLORS.text;
  ctx.font = "13px Arial, Helvetica, sans-serif";
  ctx.textAlign = "right";
  const startStr = new Date(session.startTime).toLocaleString("id-ID");
  ctx.fillText(`Session: ${startStr}`, W - 24, 32);
  ctx.fillText(
    `Duration: ${session.durationSec}s | Samples: ${session.data.ts.length} | Primary: ${GAS_CONFIG[session.primaryGas].name}`,
    W - 24,
    54
  );
  ctx.textAlign = "left";
}

function drawFooter(
  ctx: CanvasRenderingContext2D,
  session: MeasurementSession,
  imgNumber: number,
  imgTotal: number
) {
  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(0, H - 40, W, 40);
  ctx.fillStyle = COLORS.text2;
  ctx.font = "11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(
    `ECOFLAR Research - Cat Litter Odor Absorption Efficiency Study | KIR SMAN 1 Plampang`,
    24,
    H - 16
  );
  ctx.textAlign = "right";
  ctx.fillText(
    `Image ${imgNumber}/${imgTotal} | ${session.id}`,
    W - 24,
    H - 16
  );
  ctx.textAlign = "left";
}

function drawTextBlock(
  ctx: CanvasRenderingContext2D,
  x: number,
  y: number,
  w: number,
  text: string,
  fontSize = 13,
  lineHeight = 20,
  maxLines = 0, // 0 = unlimited
  maxY = 0 // 0 = no limit; stop drawing if curY exceeds maxY
) {
  ctx.fillStyle = COLORS.text;
  ctx.font = `${fontSize}px Arial, Helvetica, sans-serif`;
  const words = text.split(" ");
  let line = "";
  let curY = y;
  let lineCount = 0;
  const lines: string[] = [];
  // First, wrap all text into lines
  for (let i = 0; i < words.length; i++) {
    const test = line + words[i] + " ";
    if (ctx.measureText(test).width > w && line) {
      lines.push(line.trim());
      line = words[i] + " ";
    } else {
      line = test;
    }
  }
  if (line.trim()) lines.push(line.trim());
  // Apply maxLines limit
  const effectiveMaxLines = maxLines > 0 ? maxLines : lines.length;
  // Draw lines, respecting maxY
  for (let i = 0; i < Math.min(lines.length, effectiveMaxLines); i++) {
    if (maxY > 0 && curY > maxY) break;
    let textLine = lines[i];
    // Add ellipsis if this is the last allowed line and there are more
    if (i === effectiveMaxLines - 1 && i < lines.length - 1) {
      while (
        ctx.measureText(textLine + "...").width > w &&
        textLine.length > 0
      ) {
        textLine = textLine.slice(0, -1);
      }
      textLine += "...";
    }
    ctx.fillText(textLine, x, curY);
    curY += lineHeight;
    lineCount++;
  }
  return curY;
}

// ============================================================
// IMAGE 1: Enhanced Real-time Graph with annotations
// ============================================================
export function generateImage1_RealtimeGraph(
  session: MeasurementSession,
  ai: AIImageAnalysis
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "Real-time Sensor Graph with Annotations");

  const primary = session.primaryGas;
  const gasColor = GAS_CONFIG[primary].color;
  const data = session.data[primary];
  const stats = session.stats[primary];

  // Chart area
  const cx = 80;
  const cy = 110;
  const cw = W - 380;
  const ch = H - 200;

  // Grid
  ctx.strokeStyle = COLORS.border;
  ctx.lineWidth = 1;
  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(cx, cy, cw, ch);
  ctx.strokeRect(cx, cy, cw, ch);

  // Y axis
  if (data.length === 0) {
    ctx.fillStyle = COLORS.text2;
    ctx.font = "16px Arial, Helvetica, sans-serif";
    ctx.textAlign = "center";
    ctx.fillText("No data", cx + cw / 2, cy + ch / 2);
    return canvasToBlob(canvas);
  }

  const maxV = stats.peak * 1.1 || 1;
  const minV = Math.max(0, (stats.min === Infinity ? 0 : stats.min) * 0.9);
  const range = maxV - minV || 1;

  // Y grid lines
  ctx.strokeStyle = "#1a2a4a";
  ctx.fillStyle = COLORS.text2;
  ctx.font = "10px 'Times New Roman', Times, serif";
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

  // X axis labels (timestamps)
  ctx.textAlign = "center";
  const step = Math.max(1, Math.floor(data.length / 10));
  for (let i = 0; i < data.length; i += step) {
    const x = cx + (cw / (data.length - 1 || 1)) * i;
    const ts = session.data.ts[i];
    const t = new Date(ts).toLocaleTimeString("id-ID", {
      hour: "2-digit",
      minute: "2-digit",
      second: "2-digit",
    });
    ctx.fillText(t, x, cy + ch + 16);
  }

  // Mean line
  const meanY = cy + ch - ((stats.mean - minV) / range) * ch;
  ctx.strokeStyle = "#ffea00aa";
  ctx.lineWidth = 1.5;
  ctx.setLineDash([6, 4]);
  ctx.beginPath();
  ctx.moveTo(cx, meanY);
  ctx.lineTo(cx + cw, meanY);
  ctx.stroke();
  ctx.setLineDash([]);
  ctx.fillStyle = COLORS.yellow;
  ctx.font = "11px 'Times New Roman', Times, serif";
  ctx.textAlign = "left";
  ctx.fillText(`Mean: ${stats.mean.toFixed(4)}`, cx + 8, meanY - 4);

  // Data line
  ctx.strokeStyle = gasColor;
  ctx.lineWidth = 2.5;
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
  ctx.fillStyle = COLORS.green;
  ctx.beginPath();
  ctx.arc(px, py, 6, 0, Math.PI * 2);
  ctx.fill();
  ctx.fillStyle = COLORS.green;
  ctx.font = "bold 11px 'Times New Roman', Times, serif";
  ctx.textAlign = "center";
  ctx.fillText(`PEAK ${data[peakIdx].toFixed(4)}`, px, py - 12);

  // Min marker
  const mx = cx + (cw / (data.length - 1 || 1)) * minIdx;
  const my = cy + ch - ((data[minIdx] - minV) / range) * ch;
  ctx.fillStyle = COLORS.red;
  ctx.beginPath();
  ctx.arc(mx, my, 6, 0, Math.PI * 2);
  ctx.fill();
  ctx.font = "bold 11px 'Times New Roman', Times, serif";
  ctx.fillText(`MIN ${data[minIdx].toFixed(4)}`, mx, my + 22);

  // Detect sharp rises/drops (>2 stdDev between consecutive points)
  ctx.fillStyle = COLORS.alcohol;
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
  ctx.fillStyle = COLORS.text2;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText(`${GAS_CONFIG[primary].name} (ppm)`, cx, cy - 8);
  ctx.textAlign = "center";
  ctx.fillText("Time (HH:MM:SS)", cx + cw / 2, cy + ch + 38);

  // Right info panel
  const px2 = cx + cw + 20;
  const py2 = cy;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(px2, py2, 320, ch);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(px2, py2, 320, ch);

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("STATISTICAL VALUES", px2 + 12, py2 + 24);

  const rows: [string, string, string][] = [
    ["Peak", stats.peak.toFixed(4), COLORS.green],
    ["Min", (stats.min === Infinity ? 0 : stats.min).toFixed(4), COLORS.red],
    ["Mean", stats.mean.toFixed(4), COLORS.yellow],
    ["Std Dev", stats.stdDev.toFixed(4), COLORS.accent],
    ["CV %", stats.cv.toFixed(2), COLORS.alcohol],
    ["Start", stats.start.toFixed(4), COLORS.text2],
    ["Now", stats.now.toFixed(4), COLORS.text],
    ["Delta", stats.delta.toFixed(4), COLORS.purple],
    ["Eff %", stats.eff.toFixed(1) + "%", COLORS.green],
    ["Trend", (stats.trend >= 0 ? "+" : "") + stats.trend.toFixed(4), stats.trend >= 0 ? COLORS.green : COLORS.red],
    ["Samples", String(stats.n), COLORS.text2],
    ["Duration", session.durationSec + "s", COLORS.text2],
    ["Rise points", String(riseCount), COLORS.alcohol],
    ["Drop points", String(dropCount), COLORS.alcohol],
  ];
  rows.forEach((r, i) => {
    const yy = py2 + 50 + i * 22;
    ctx.fillStyle = r[2];
    ctx.font = "12px Arial, Helvetica, sans-serif";
    ctx.fillText(r[0], px2 + 12, yy);
    ctx.fillStyle = COLORS.text;
    ctx.font = "bold 12px 'Times New Roman', Times, serif";
    ctx.textAlign = "right";
    ctx.fillText(r[1], px2 + 308, yy);
    ctx.textAlign = "left";
  });

  // AI insight at bottom — neatly placed, no overlap with footer
  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.fillText("AI INSIGHT", 80, H - 110);
  ctx.fillStyle = COLORS.text;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  drawTextBlock(ctx, 80, H - 92, W - 160, ai.insight, 12, 16, 2, H - 50);

  drawFooter(ctx, session, 1, 6);
  return canvasToBlob(canvas);
}

// ============================================================
// IMAGE 2: 3D Surface Visualization (MATLAB-like)
// ============================================================
export function generateImage2_3DSurface(
  session: MeasurementSession,
  ai: AIImageAnalysis
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "3D Surface Visualization (MATLAB-style)");

  const primary = session.primaryGas;
  const data = session.data[primary];
  const stats = session.stats[primary];

  // 3D surface area
  const ox = 200;
  const oy = 140;
  const sw = 700;
  const sh = 400; // Reduced from 480 to prevent overlap with text

  // Isometric projection parameters
  const angleX = 0.55; // tilt
  const angleZ = 0.7; // rotation

  // Draw axes frame (3D box)
  ctx.strokeStyle = COLORS.border;
  ctx.lineWidth = 1.5;

  // Build the surface: x = time, y = value, draw as grid of quads
  if (data.length < 2) {
    ctx.fillStyle = COLORS.text2;
    ctx.font = "16px Arial, Helvetica, sans-serif";
    ctx.fillText("Insufficient data for 3D surface", ox, oy + sh / 2);
    drawFooter(ctx, session, 2, 6);
    return canvasToBlob(canvas);
  }

  const maxV = stats.peak || 1;
  const minV = stats.min === Infinity ? 0 : stats.min;
  const range = maxV - minV || 1;

  // Resample to ~40 columns for surface
  const cols = Math.min(40, data.length);
  const rows = 20;
  const sampled: number[] = [];
  for (let i = 0; i < cols; i++) {
    const idx = Math.floor((i / (cols - 1)) * (data.length - 1));
    sampled.push(data[idx]);
  }

  // Project 3D point (gx, gy, gz) to 2D
  function project(gx: number, gy: number, gz: number): [number, number] {
    // gx in [0,1] (time), gy in [0,1] (depth), gz in [0,1] (height)
    const x3 = gx * sw;
    const y3 = gy * 60; // depth offset
    const z3 = gz * sh;
    // rotate around Z (for isometric feel)
    const rx = x3 - sw / 2;
    const ry = z3 - sh / 2;
    const sx = ox + sw / 2 + rx * Math.cos(angleZ) - y3 * Math.sin(angleZ) * 0.5;
    const sy = oy + sh - ry + y3 * Math.cos(angleX);
    return [sx, sy];
  }

  // Draw back grid
  ctx.strokeStyle = "#152040";
  ctx.lineWidth = 1;
  for (let i = 0; i <= 5; i++) {
    const gy = i / 5;
    const [x1, y1] = project(0, gy, 0);
    const [x2, y2] = project(1, gy, 0);
    ctx.beginPath();
    ctx.moveTo(x1, y1);
    ctx.lineTo(x2, y2);
    ctx.stroke();
  }

  // Draw surface quads
  const heightAt = (col: number, row: number): number => {
    const v = sampled[col];
    return (v - minV) / range;
  };

  for (let i = 0; i < cols - 1; i++) {
    for (let j = 0; j < rows; j++) {
      const gy = j / rows;
      const gy2 = (j + 1) / rows;
      const gx = i / (cols - 1);
      const gx2 = (i + 1) / (cols - 1);

      const z1 = heightAt(i, j);
      const z2 = heightAt(i + 1, j);

      const [p1x, p1y] = project(gx, gy, z1);
      const [p2x, p2y] = project(gx2, gy, z2);
      const [p3x, p3y] = project(gx2, gy2, z2);
      const [p4x, p4y] = project(gx, gy2, z1);

      // Color based on height (heatmap)
      const avgZ = (z1 + z2) / 2;
      const color = heatmapColor(avgZ);

      ctx.fillStyle = color;
      ctx.strokeStyle = color;
      ctx.beginPath();
      ctx.moveTo(p1x, p1y);
      ctx.lineTo(p2x, p2y);
      ctx.lineTo(p3x, p3y);
      ctx.lineTo(p4x, p4y);
      ctx.closePath();
      ctx.fill();
      ctx.stroke();
    }
  }

  // Draw axis labels
  ctx.fillStyle = COLORS.text2;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  ctx.fillText("Time →", ox + sw / 2, oy + sh + 30);
  ctx.save();
  ctx.translate(ox - 50, oy + sh / 2);
  ctx.rotate(-Math.PI / 2);
  ctx.fillText(`${GAS_CONFIG[primary].name} (ppm)`, 0, 0);
  ctx.restore();
  ctx.fillText("Depth (sample layer)", ox + sw - 60, oy - 20);

  // Color legend (heatmap)
  const lx = W - 100;
  const ly = oy;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(lx - 10, ly - 10, 80, sh + 20);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(lx - 10, ly - 10, 80, sh + 20);
  ctx.fillStyle = COLORS.text;
  ctx.font = "bold 11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "center";
  ctx.fillText("Heatmap", lx + 30, ly - 16);
  ctx.textAlign = "left";
  for (let i = 0; i < 50; i++) {
    const t = 1 - i / 49;
    ctx.fillStyle = heatmapColor(t);
    ctx.fillRect(lx, ly + (i * sh) / 50, 60, sh / 50 + 1);
  }
  ctx.fillStyle = COLORS.text;
  ctx.font = "10px 'Times New Roman', Times, serif";
  ctx.textAlign = "left";
  ctx.fillText(maxV.toFixed(3), lx + 66, ly + 10);
  ctx.fillText(minV.toFixed(3), lx + 66, ly + sh);

  // AI caption — neatly placed above footer, no overlap
  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.fillText("AI ANALYSIS", 60, H - 110);
  ctx.fillStyle = COLORS.text;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  drawTextBlock(ctx, 60, H - 92, W - 120, ai.insight, 12, 16, 2, H - 50);

  drawFooter(ctx, session, 2, 6);
  return canvasToBlob(canvas);
}

function heatmapColor(t: number): string {
  // 0 = blue (low), 0.5 = green/yellow (mid), 1 = red (high)
  t = Math.max(0, Math.min(1, t));
  let r: number, g: number, b: number;
  if (t < 0.25) {
    const k = t / 0.25;
    r = 0;
    g = Math.floor(k * 200);
    b = Math.floor(255 - k * 55);
  } else if (t < 0.5) {
    const k = (t - 0.25) / 0.25;
    r = Math.floor(k * 100);
    g = Math.floor(200 + k * 55);
    b = Math.floor(200 - k * 200);
  } else if (t < 0.75) {
    const k = (t - 0.5) / 0.25;
    r = Math.floor(100 + k * 155);
    g = 255;
    b = 0;
  } else {
    const k = (t - 0.75) / 0.25;
    r = 255;
    g = Math.floor(255 - k * 200);
    b = 0;
  }
  return `rgb(${r},${g},${b})`;
}

// ============================================================
// IMAGE 3: 3D Statistical Distribution (3D bars)
// ============================================================
export function generateImage3_3DStats(
  session: MeasurementSession,
  ai: AIImageAnalysis
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "3D Statistical Distribution Analysis");

  const stats = session.stats;

  // Build histogram for primary gas
  const primary = session.primaryGas;
  const data = session.data[primary];
  const s = stats[primary];

  const bins = 12;
  const hist: number[] = new Array(bins).fill(0);
  if (data.length && s.peak > (s.min === Infinity ? 0 : s.min)) {
    const lo = s.min === Infinity ? 0 : s.min;
    const hi = s.peak;
    const bw = (hi - lo) / bins || 1;
    for (const v of data) {
      let b = Math.floor((v - lo) / bw);
      if (b >= bins) b = bins - 1;
      if (b < 0) b = 0;
      hist[b]++;
    }
  }

  // Left: 3D bar chart of histogram
  const ox = 80;
  const oy = 140;
  const bw = 520;
  const bh = 320; // Reduced from 380 to prevent overlap with text

  // floor grid
  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(ox, oy + bh, bw, 40);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(ox, oy + bh, bw, 40);

  const maxCount = Math.max(...hist, 1);
  const barW = bw / bins;
  const depth = 30;

  for (let i = 0; i < bins; i++) {
    const barH = (hist[i] / maxCount) * bh;
    const x = ox + i * barW;
    const y = oy + bh - barH;
    const t = i / (bins - 1);
    const col = heatmapColor(t);

    // Front face
    ctx.fillStyle = col;
    ctx.fillRect(x + 4, y, barW - 8, barH);
    // Top face (3D)
    ctx.fillStyle = shade(col, 1.3);
    ctx.beginPath();
    ctx.moveTo(x + 4, y);
    ctx.lineTo(x + barW - 4, y);
    ctx.lineTo(x + barW - 4 + depth * 0.5, y - depth * 0.5);
    ctx.lineTo(x + 4 + depth * 0.5, y - depth * 0.5);
    ctx.closePath();
    ctx.fill();
    // Right face (3D)
    ctx.fillStyle = shade(col, 0.7);
    ctx.beginPath();
    ctx.moveTo(x + barW - 4, y);
    ctx.lineTo(x + barW - 4 + depth * 0.5, y - depth * 0.5);
    ctx.lineTo(x + barW - 4 + depth * 0.5, y + barH - depth * 0.5);
    ctx.lineTo(x + barW - 4, y + barH);
    ctx.closePath();
    ctx.fill();

    // Count label
    if (hist[i] > 0) {
      ctx.fillStyle = COLORS.text;
      ctx.font = "10px 'Times New Roman', Times, serif";
      ctx.textAlign = "center";
      ctx.fillText(String(hist[i]), x + barW / 2, y - 8);
    }
  }

  // Y axis
  ctx.strokeStyle = COLORS.border;
  ctx.beginPath();
  ctx.moveTo(ox, oy);
  ctx.lineTo(ox, oy + bh);
  ctx.stroke();
  ctx.fillStyle = COLORS.text2;
  ctx.font = "10px 'Times New Roman', Times, serif";
  ctx.textAlign = "right";
  for (let i = 0; i <= 4; i++) {
    const y = oy + bh - (bh / 4) * i;
    ctx.fillText(String(Math.round((maxCount / 4) * i)), ox - 6, y + 3);
  }

  ctx.fillStyle = COLORS.text2;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  ctx.textAlign = "center";
  ctx.fillText(`${GAS_CONFIG[primary].name} value bins`, ox + bw / 2, oy + bh + 60);
  ctx.save();
  ctx.translate(ox - 40, oy + bh / 2);
  ctx.rotate(-Math.PI / 2);
  ctx.fillText("Frequency", 0, 0);
  ctx.restore();

  // Right: 3D stats comparison bars for all gases
  const rx = 660;
  const ry = 140;
  const rw = 540;
  const rh = 380;

  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(rx, ry, rw, rh);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(rx, ry, rw, rh);

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("3D STATISTICAL COMPARISON", rx + 12, ry + 24);

  const metrics: { key: string; label: string; color: string }[] = [
    { key: "peak", label: "Peak", color: COLORS.green },
    { key: "mean", label: "Mean", color: COLORS.yellow },
    { key: "stdDev", label: "StdDev", color: COLORS.accent },
    { key: "delta", label: "Delta", color: COLORS.purple },
  ];

  const gases = GAS_KEYS.filter((g) => session.gases.includes(g));
  const groupW = rw / (metrics.length + 1);
  const maxVal = Math.max(
    ...gases.flatMap((g) =>
      metrics.map((m) => (stats[g] as unknown as Record<string, number>)[m.key] || 0)
    ),
    0.001
  );

  gases.forEach((gas, gi) => {
    metrics.forEach((m, mi) => {
      const val = (stats[gas] as unknown as Record<string, number>)[m.key] || 0;
      const barH = (val / maxVal) * (rh - 80);
      const x = rx + 30 + mi * groupW + gi * 14;
      const y = ry + rh - 30 - barH;
      const col = m.color;
      // Front
      ctx.fillStyle = col;
      ctx.fillRect(x, y, 18, barH);
      // Top
      ctx.fillStyle = shade(col, 1.3);
      ctx.beginPath();
      ctx.moveTo(x, y);
      ctx.lineTo(x + 18, y);
      ctx.lineTo(x + 18 + 8, y - 6);
      ctx.lineTo(x + 8, y - 6);
      ctx.closePath();
      ctx.fill();
      // Side
      ctx.fillStyle = shade(col, 0.7);
      ctx.beginPath();
      ctx.moveTo(x + 18, y);
      ctx.lineTo(x + 18 + 8, y - 6);
      ctx.lineTo(x + 18 + 8, y + barH - 6);
      ctx.lineTo(x + 18, y + barH);
      ctx.closePath();
      ctx.fill();
    });
  });

  // Legend for gases
  let lx = rx + 12;
  const ly = ry + rh - 18;
  ctx.font = "11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  gases.forEach((g, gi) => {
    ctx.fillStyle = GAS_CONFIG[g].color;
    ctx.fillRect(lx, ly - 8, 10, 10);
    ctx.fillStyle = COLORS.text;
    ctx.fillText(GAS_CONFIG[g].name, lx + 14, ly);
    lx += 80;
  });

  // AI analysis — neatly placed above footer, no overlap
  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.fillText("AI DISTRIBUTION INSIGHT", 60, H - 110);
  ctx.fillStyle = COLORS.text;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  drawTextBlock(ctx, 60, H - 92, W - 120, ai.insight, 12, 16, 2, H - 50);

  drawFooter(ctx, session, 3, 6);
  return canvasToBlob(canvas);
}

function shade(hex: string, factor: number): string {
  // hex like #rrggbb or rgb(r,g,b)
  let r: number, g: number, b: number;
  if (hex.startsWith("#")) {
    r = parseInt(hex.slice(1, 3), 16);
    g = parseInt(hex.slice(3, 5), 16);
    b = parseInt(hex.slice(5, 7), 16);
  } else {
    const m = hex.match(/\d+/g);
    if (!m) return hex;
    [r, g, b] = m.map(Number);
  }
  r = Math.min(255, Math.max(0, Math.round(r * factor)));
  g = Math.min(255, Math.max(0, Math.round(g * factor)));
  b = Math.min(255, Math.max(0, Math.round(b * factor)));
  return `rgb(${r},${g},${b})`;
}

// ============================================================
// IMAGE 4: Percentage Analysis with Formulas
// ============================================================
export function generateImage4_Percentage(
  session: MeasurementSession,
  ai: AIImageAnalysis
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "Percentage & Efficiency Analysis with Formulas");

  const stats = session.stats;
  const primary = session.primaryGas;

  // Left: donut charts for each gas (Eff%)
  const gases = GAS_KEYS.filter((g) => session.gases.includes(g));
  const donutSize = 160;
  let dx = 100;
  const dy = 150;

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("EFFICIENCY (Eff%) PER GAS", 60, 130);

  gases.forEach((g, i) => {
    const s = stats[g];
    const cx = dx + i * 220 + donutSize / 2;
    const cy = dy + donutSize / 2;
    const eff = Math.min(100, Math.max(0, s.eff));
    const col = GAS_CONFIG[g].color;

    // Donut background
    ctx.beginPath();
    ctx.arc(cx, cy, donutSize / 2, 0, Math.PI * 2);
    ctx.lineWidth = 22;
    ctx.strokeStyle = COLORS.panel2;
    ctx.stroke();

    // Donut value
    ctx.beginPath();
    ctx.arc(cx, cy, donutSize / 2, -Math.PI / 2, -Math.PI / 2 + (eff / 100) * Math.PI * 2);
    ctx.strokeStyle = col;
    ctx.stroke();

    // Center text
    ctx.fillStyle = COLORS.text;
    ctx.font = "bold 22px 'Times New Roman', Times, serif";
    ctx.textAlign = "center";
    ctx.fillText(eff.toFixed(1) + "%", cx, cy + 4);
    ctx.fillStyle = COLORS.text2;
    ctx.font = "11px Arial, Helvetica, sans-serif";
    ctx.fillText(GAS_CONFIG[g].name, cx, cy + 24);

    // Mini stats below
    ctx.fillStyle = COLORS.text2;
    ctx.font = "10px Arial, Helvetica, sans-serif";
    ctx.textAlign = "center";
    ctx.fillText(`Peak: ${s.peak.toFixed(3)}`, cx, cy + 50);
    ctx.fillText(`Min: ${(s.min === Infinity ? 0 : s.min).toFixed(3)}`, cx, cy + 64);
  });

  // Middle: bar chart - gas composition percentages
  const bx = 80;
  const by = 380;
  const bw = W - 160;
  const bh = 200;

  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(bx, by, bw, bh);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(bx, by, bw, bh);

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("RELATIVE GAS CONTRIBUTION (%)", bx + 12, by + 24);

  const totalPeak = gases.reduce((a, g) => a + stats[g].peak, 0) || 1;
  const barH = 100;
  let curX = bx + 40;
  const plotW = bw - 80;
  gases.forEach((g) => {
    const pct = (stats[g].peak / totalPeak) * 100;
    const segW = (pct / 100) * plotW;
    const col = GAS_CONFIG[g].color;
    // 3D bar
    ctx.fillStyle = col;
    ctx.fillRect(curX, by + 80, segW, barH);
    ctx.fillStyle = shade(col, 1.3);
    ctx.beginPath();
    ctx.moveTo(curX, by + 80);
    ctx.lineTo(curX + segW, by + 80);
    ctx.lineTo(curX + segW + 8, by + 72);
    ctx.lineTo(curX + 8, by + 72);
    ctx.closePath();
    ctx.fill();
    ctx.fillStyle = COLORS.text;
    ctx.font = "bold 12px 'Times New Roman', Times, serif";
    ctx.textAlign = "center";
    if (segW > 40) {
      ctx.fillText(pct.toFixed(1) + "%", curX + segW / 2, by + 130);
      ctx.font = "10px Arial, Helvetica, sans-serif";
      ctx.fillText(GAS_CONFIG[g].name, curX + segW / 2, by + 145);
    }
    curX += segW;
  });

  // Right side: formulas
  const fx = 80;
  const fy = 620;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(fx, fy, W - 160, H - fy - 60);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(fx, fy, W - 160, H - fy - 60);

  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("MATHEMATICAL FORMULAS", fx + 12, fy + 22);

  const formulas: [string, string, string][] = [
    ["Eff%", `Eff% = (Peak − Min) / Peak × 100`, COLORS.green],
    ["Delta", `Δ = Peak − Min = ${stats[primary].delta.toFixed(4)}`, COLORS.purple],
    ["CV%", `CV% = (StdDev / Mean) × 100 = ${stats[primary].cv.toFixed(2)}%`, COLORS.alcohol],
    ["StdDev", `σ = √(Σ(xᵢ − x̄)² / (n−1)) = ${stats[primary].stdDev.toFixed(4)}`, COLORS.accent],
    ["Mean", `x̄ = (Σxᵢ) / n = ${stats[primary].mean.toFixed(4)}`, COLORS.yellow],
    ["Trend", `Trend = Now − Start = ${stats[primary].trend.toFixed(4)}`, stats[primary].trend >= 0 ? COLORS.green : COLORS.red],
  ];
  formulas.forEach((f, i) => {
    const yy = fy + 50 + i * 26;
    ctx.fillStyle = f[2];
    ctx.font = "bold 12px 'Times New Roman', Times, serif";
    ctx.fillText(f[0], fx + 16, yy);
    ctx.fillStyle = COLORS.text;
    ctx.font = "12px 'Times New Roman', Times, serif";
    ctx.fillText(f[1], fx + 90, yy);
  });

  // AI insight — neatly placed above footer
  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 12px Arial, Helvetica, sans-serif";
  ctx.fillText("AI ANALYSIS", fx + 16, fy + H - fy - 78);
  ctx.fillStyle = COLORS.text;
  ctx.font = "11px Arial, Helvetica, sans-serif";
  drawTextBlock(ctx, fx + 16, fy + H - fy - 62, W - fx - 32, ai.caption, 11, 14, 1, H - 50);

  drawFooter(ctx, session, 4, 6);
  return canvasToBlob(canvas);
}

// ============================================================
// IMAGE 5: Delta Analysis with Formulas
// ============================================================
export function generateImage5_Delta(
  session: MeasurementSession,
  ai: AIImageAnalysis
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "Delta & Trend Analysis with Formulas");

  const primary = session.primaryGas;
  const data = session.data[primary];
  const stats = session.stats[primary];
  const deltas = session.data[`d${primary === "nh3" ? "N" : primary === "co2" ? "C" : primary === "co" ? "Co" : "A"}`];

  // Chart area
  const cx = 80;
  const cy = 130;
  const cw = W - 380;
  const ch = 400; // Reduced from 460 to prevent overlap with text

  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(cx, cy, cw, ch);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(cx, cy, cw, ch);

  if (deltas.length === 0) {
    ctx.fillStyle = COLORS.text2;
    ctx.font = "16px Arial, Helvetica, sans-serif";
    ctx.textAlign = "center";
    ctx.fillText("No delta data", cx + cw / 2, cy + ch / 2);
  } else {
    const maxD = Math.max(...deltas.map(Math.abs), 0.001);

    // Zero line
    const zy = cy + ch / 2;
    ctx.strokeStyle = COLORS.border;
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(cx, zy);
    ctx.lineTo(cx + cw, zy);
    ctx.stroke();

    // Y labels
    ctx.fillStyle = COLORS.text2;
    ctx.font = "10px 'Times New Roman', Times, serif";
    ctx.textAlign = "right";
    for (let i = 0; i <= 4; i++) {
      const y = cy + (ch / 4) * i;
      const val = maxD - (2 * maxD / 4) * i;
      ctx.fillText(val.toFixed(4), cx - 6, y + 3);
    }

    // Delta bars
    const step = cw / deltas.length;
    for (let i = 0; i < deltas.length; i++) {
      const d = deltas[i];
      const x = cx + step * i;
      const barH = (Math.abs(d) / maxD) * (ch / 2);
      if (d >= 0) {
        ctx.fillStyle = COLORS.green + "cc";
        ctx.fillRect(x, zy - barH, Math.max(1, step - 0.5), barH);
      } else {
        ctx.fillStyle = COLORS.red + "cc";
        ctx.fillRect(x, zy, Math.max(1, step - 0.5), barH);
      }
    }

    // Cumulative trend line
    ctx.strokeStyle = COLORS.accent;
    ctx.lineWidth = 2;
    ctx.beginPath();
    let cum = 0;
    const cumValues: number[] = [];
    for (let i = 0; i < deltas.length; i++) {
      cum += deltas[i];
      cumValues.push(cum);
    }
    const maxCum = Math.max(...cumValues.map(Math.abs), 0.001);
    for (let i = 0; i < cumValues.length; i++) {
      const x = cx + step * i + step / 2;
      const y = zy - (cumValues[i] / maxCum) * (ch / 2 - 10);
      if (i === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.stroke();

    // X labels
    ctx.fillStyle = COLORS.text2;
    ctx.font = "10px Arial, Helvetica, sans-serif";
    ctx.textAlign = "center";
    const xstep = Math.max(1, Math.floor(deltas.length / 8));
    for (let i = 0; i < deltas.length; i += xstep) {
      const x = cx + step * i + step / 2;
      ctx.fillText(`t${i + 1}`, x, cy + ch + 16);
    }
  }

  // Axis labels
  ctx.fillStyle = COLORS.text2;
  ctx.font = "12px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("Δ value (ppm)", cx, cy - 8);
  ctx.textAlign = "center";
  ctx.fillText("Sample index", cx + cw / 2, cy + ch + 38);

  // Legend
  ctx.fillStyle = COLORS.green;
  ctx.fillRect(cx + 10, cy + ch - 30, 12, 12);
  ctx.fillStyle = COLORS.text;
  ctx.font = "11px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("Positive Δ (rise)", cx + 28, cy + ch - 20);
  ctx.fillStyle = COLORS.red;
  ctx.fillRect(cx + 140, cy + ch - 30, 12, 12);
  ctx.fillStyle = COLORS.text;
  ctx.fillText("Negative Δ (drop)", cx + 158, cy + ch - 20);
  ctx.strokeStyle = COLORS.accent;
  ctx.lineWidth = 2;
  ctx.beginPath();
  ctx.moveTo(cx + 290, cy + ch - 24);
  ctx.lineTo(cx + 320, cy + ch - 24);
  ctx.stroke();
  ctx.fillStyle = COLORS.text;
  ctx.fillText("Cumulative trend", cx + 326, cy + ch - 20);

  // Right panel: delta stats
  const px2 = cx + cw + 20;
  const py2 = cy;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(px2, py2, 320, ch);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(px2, py2, 320, ch);

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("DELTA STATISTICS", px2 + 12, py2 + 24);

  const posDeltas = deltas.filter((d) => d > 0);
  const negDeltas = deltas.filter((d) => d < 0);
  const rows: [string, string, string][] = [
    ["Max Δ", Math.max(...deltas, 0).toFixed(4), COLORS.green],
    ["Min Δ", Math.min(...deltas, 0).toFixed(4), COLORS.red],
    ["Avg Δ", (deltas.reduce((a, b) => a + b, 0) / deltas.length).toFixed(4), COLORS.yellow],
    ["Rise points", String(posDeltas.length), COLORS.green],
    ["Drop points", String(negDeltas.length), COLORS.red],
    ["Net trend", stats.trend.toFixed(4), stats.trend >= 0 ? COLORS.green : COLORS.red],
    ["Peak", stats.peak.toFixed(4), COLORS.green],
    ["Min", (stats.min === Infinity ? 0 : stats.min).toFixed(4), COLORS.red],
    ["Eff%", stats.eff.toFixed(1) + "%", COLORS.purple],
  ];
  rows.forEach((r, i) => {
    const yy = py2 + 50 + i * 24;
    ctx.fillStyle = r[2];
    ctx.font = "12px Arial, Helvetica, sans-serif";
    ctx.fillText(r[0], px2 + 12, yy);
    ctx.fillStyle = COLORS.text;
    ctx.font = "bold 12px 'Times New Roman', Times, serif";
    ctx.textAlign = "right";
    ctx.fillText(r[1], px2 + 308, yy);
    ctx.textAlign = "left";
  });

  // Formula box
  const fy = 620;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(80, fy, W - 160, H - fy - 60);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(80, fy, W - 160, H - fy - 60);

  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 13px Arial, Helvetica, sans-serif";
  ctx.fillText("DELTA FORMULAS", 96, fy + 22);

  const df: [string, string][] = [
    ["Δₜ", `Δₜ = xₜ − xₜ₋₁  (instantaneous change)`],
    ["Net Δ", `Net Δ = xₙ − x₀ = ${stats.trend.toFixed(4)}`],
    ["Max rate", `Max rate = max(|Δₜ|) = ${Math.max(...deltas.map(Math.abs), 0).toFixed(4)} ppm/sample`],
    ["Stability", `Stability = 1 − (CV% / 100) = ${(100 - stats.cv).toFixed(2)}%`],
    ["Volatility", `Volatility = σ(Δₜ) = ${stddev(deltas).toFixed(4)}`],
  ];
  df.forEach((f, i) => {
    const yy = fy + 48 + i * 24;
    ctx.fillStyle = COLORS.accent;
    ctx.font = "bold 12px 'Times New Roman', Times, serif";
    ctx.fillText(f[0], 110, yy);
    ctx.fillStyle = COLORS.text;
    ctx.font = "12px 'Times New Roman', Times, serif";
    ctx.fillText(f[1], 180, yy);
  });

  // AI insight — neatly placed above footer
  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 12px Arial, Helvetica, sans-serif";
  ctx.fillText("AI ANALYSIS", 96, fy + H - fy - 72);
  ctx.fillStyle = COLORS.text;
  ctx.font = "11px Arial, Helvetica, sans-serif";
  drawTextBlock(ctx, 96, fy + H - fy - 56, W - 192, ai.caption, 11, 14, 1, H - 50);

  drawFooter(ctx, session, 5, 6);
  return canvasToBlob(canvas);
}

function stddev(arr: number[]): number {
  if (arr.length < 2) return 0;
  const m = arr.reduce((a, b) => a + b, 0) / arr.length;
  const v = arr.reduce((a, b) => a + (b - m) * (b - m), 0) / (arr.length - 1);
  return Math.sqrt(v);
}

// ============================================================
// IMAGE 6: AI Conclusions & Summary
// ============================================================
export function generateImage6_Conclusions(
  session: MeasurementSession,
  ai: AIImageAnalysis,
  overallSummary: string,
  keyFindings: string[]
): Blob {
  const [canvas, ctx] = newCanvas();
  drawBase(ctx, session, "AI Conclusions & Comprehensive Summary");

  // Overall summary panel
  const sx = 60;
  const sy = 110;
  const sw = W - 120;
  const sh = 180;

  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(sx, sy, sw, sh);
  ctx.strokeStyle = COLORS.purple;
  ctx.lineWidth = 2;
  ctx.strokeRect(sx, sy, sw, sh);

  ctx.fillStyle = COLORS.purple;
  ctx.font = "bold 16px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("EXECUTIVE SUMMARY", sx + 16, sy + 28);

  ctx.fillStyle = COLORS.text;
  let yy = drawTextBlock(ctx, sx + 16, sy + 50, sw - 32, overallSummary, 13, 20);

  // Key findings
  const fy = sy + sh + 16;
  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 15px Arial, Helvetica, sans-serif";
  ctx.fillText("KEY FINDINGS", sx + 16, fy + 20);

  keyFindings.slice(0, 6).forEach((finding, i) => {
    const fyy = fy + 44 + i * 28;
    // Number badge
    ctx.fillStyle = COLORS.purple;
    ctx.beginPath();
    ctx.arc(sx + 28, fyy - 4, 11, 0, Math.PI * 2);
    ctx.fill();
    ctx.fillStyle = "#fff";
    ctx.font = "bold 11px 'Times New Roman', Times, serif";
    ctx.textAlign = "center";
    ctx.fillText(String(i + 1), sx + 28, fyy);
    // Finding text
    ctx.fillStyle = COLORS.text;
    ctx.font = "12px Arial, Helvetica, sans-serif";
    ctx.textAlign = "left";
    const trimmed =
      finding.length > 110 ? finding.slice(0, 107) + "..." : finding;
    ctx.fillText(trimmed, sx + 50, fyy);
  });

  // Bottom: comparison table of all gases
  const ty = 560;
  ctx.fillStyle = COLORS.panel2;
  ctx.fillRect(sx, ty, sw, H - ty - 60);
  ctx.strokeStyle = COLORS.border;
  ctx.strokeRect(sx, ty, sw, H - ty - 60);

  ctx.fillStyle = COLORS.accent;
  ctx.font = "bold 14px Arial, Helvetica, sans-serif";
  ctx.textAlign = "left";
  ctx.fillText("COMPLETE STATISTICAL TABLE", sx + 16, ty + 24);

  // Table header
  const cols = ["Gas", "Peak", "Min", "Mean", "StdDev", "CV%", "Eff%", "Trend"];
  const colW = (sw - 32) / cols.length;
  ctx.fillStyle = COLORS.panel;
  ctx.fillRect(sx + 16, ty + 36, sw - 32, 28);
  cols.forEach((c, i) => {
    ctx.fillStyle = COLORS.accent;
    ctx.font = "bold 11px 'Times New Roman', Times, serif";
    ctx.textAlign = i === 0 ? "left" : "center";
    ctx.fillText(c, sx + 24 + colW * i + (i === 0 ? 0 : colW / 2), ty + 54);
  });

  // Table rows
  GAS_KEYS.filter((g) => session.gases.includes(g)).forEach((g, ri) => {
    const s = session.stats[g];
    const ry2 = ty + 70 + ri * 26;
    if (ri % 2 === 0) {
      ctx.fillStyle = "#0a1530";
      ctx.fillRect(sx + 16, ry2 - 18, sw - 32, 26);
    }
    const vals = [
      GAS_CONFIG[g].name,
      s.peak.toFixed(3),
      (s.min === Infinity ? 0 : s.min).toFixed(3),
      s.mean.toFixed(3),
      s.stdDev.toFixed(3),
      s.cv.toFixed(1),
      s.eff.toFixed(1) + "%",
      (s.trend >= 0 ? "+" : "") + s.trend.toFixed(3),
    ];
    vals.forEach((v, i) => {
      ctx.fillStyle = i === 0 ? GAS_CONFIG[g].color : COLORS.text;
      ctx.font = i === 0 ? "bold 12px 'Times New Roman', Times, serif" : "12px 'Times New Roman', Times, serif";
      ctx.textAlign = i === 0 ? "left" : "center";
      ctx.fillText(v, sx + 24 + colW * i + (i === 0 ? 0 : colW / 2), ry2);
    });
  });

  drawFooter(ctx, session, 6, 6);
  return canvasToBlob(canvas);
}

// ============================================================
// Generate all 6 images
// ============================================================
export function generateAllImages(
  session: MeasurementSession,
  ai: {
    images: AIImageAnalysis[];
    overallSummary: string;
    keyFindings: string[];
  }
): { blob: Blob; name: string; title: string }[] {
  const imgs = ai.images;
  return [
    {
      blob: generateImage1_RealtimeGraph(session, imgs[0]),
      name: "01_Realtime_Graph",
      title: imgs[0].title,
    },
    {
      blob: generateImage2_3DSurface(session, imgs[1]),
      name: "02_3D_Surface",
      title: imgs[1].title,
    },
    {
      blob: generateImage3_3DStats(session, imgs[2]),
      name: "03_3D_Statistics",
      title: imgs[2].title,
    },
    {
      blob: generateImage4_Percentage(session, imgs[3]),
      name: "04_Percentage_Formulas",
      title: imgs[3].title,
    },
    {
      blob: generateImage5_Delta(session, imgs[4]),
      name: "05_Delta_Analysis",
      title: imgs[4].title,
    },
    {
      blob: generateImage6_Conclusions(
        session,
        imgs[5],
        ai.overallSummary,
        ai.keyFindings
      ),
      name: "06_AI_Conclusions",
      title: imgs[5].title,
    },
  ];
}

function canvasToBlob(canvas: HTMLCanvasElement): Blob {
  // Synchronous conversion via toDataURL (JPG)
  const dataUrl = canvas.toDataURL("image/jpeg", 0.92);
  const base64 = dataUrl.split(",")[1];
  const bin = atob(base64);
  const len = bin.length;
  const bytes = new Uint8Array(len);
  for (let i = 0; i < len; i++) bytes[i] = bin.charCodeAt(i);
  return new Blob([bytes], { type: "image/jpeg" });
}

export function canvasToJpegDataURL(canvas: HTMLCanvasElement): string {
  return canvas.toDataURL("image/jpeg", 0.92);
}
