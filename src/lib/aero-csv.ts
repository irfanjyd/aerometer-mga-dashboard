import { MeasurementSession } from "./aero-types";

// Generate sensor CSV (Excel-compatible with BOM)
export function generateSensorCSV(session: MeasurementSession): string {
  const BOM = "\uFEFF";
  const header =
    "No,Timestamp,NH3_ppm,CO2_ppm,CO_ppm,Alcohol_ppm,Temp_C,Humi_pct,ADC_raw,Vout_V,Rs_kOhm,Rs_R0_Ratio,Delta_NH3,Delta_CO2,Delta_CO,Delta_Alcohol\r\n";
  let body = "";
  const d = session.data;
  for (let i = 0; i < d.ts.length; i++) {
    body +=
      `${i + 1},` +
      `"${d.ts[i]}",` +
      `${fv(d.nh3[i], 4)},` +
      `${fv(d.co2[i], 2)},` +
      `${fv(d.co[i], 4)},` +
      `${fv(d.alcohol[i], 4)},` +
      `${fv(d.temp[i], 2)},` +
      `${fv(d.humi[i], 2)},` +
      `${fv(d.adc[i], 2)},` +
      `${fv(d.vout[i], 5)},` +
      `${fv(d.rs[i], 5)},` +
      `${fv(d.ratio[i], 5)},` +
      `${fv(d.dN[i], 4)},` +
      `${fv(d.dC[i], 4)},` +
      `${fv(d.dCo[i], 4)},` +
      `${fv(d.dA[i], 4)}\r\n`;
  }
  return BOM + header + body;
}

// Generate debug CSV - includes all stats per gas + raw debug log lines
export function generateDebugCSV(session: MeasurementSession): string {
  const BOM = "\uFEFF";
  let out = "";

  // Section 1: Session metadata
  out += "=== AEROMETER MGA - DEBUG REPORT ===\r\n";
  out += `Session ID,${session.id}\r\n`;
  out += `Start Time,${session.startTime}\r\n`;
  out += `End Time,${session.endTime}\r\n`;
  out += `Duration (sec),${session.durationSec}\r\n`;
  out += `Primary Gas,${session.primaryGas}\r\n`;
  out += `Gases Monitored,${session.gases.join("; ")}\r\n`;
  out += `Total Samples,${session.data.ts.length}\r\n`;
  out += "\r\n";

  // Section 2: Statistical summary per gas
  out += "=== STATISTICAL SUMMARY ===\r\n";
  out +=
    "Gas,Peak,Min,Mean,StdDev,CV%,Start,Now,Delta,Eff%,Trend,Samples\r\n";
  (["nh3", "co2", "co", "alcohol"] as const).forEach((gas) => {
    const s = session.stats[gas];
    out +=
      `${gas.toUpperCase()},` +
      `${s.peak.toFixed(4)},` +
      `${s.min === Infinity ? 0 : s.min.toFixed(4)},` +
      `${s.mean.toFixed(4)},` +
      `${s.stdDev.toFixed(4)},` +
      `${s.cv.toFixed(2)},` +
      `${s.start.toFixed(4)},` +
      `${s.now.toFixed(4)},` +
      `${s.delta.toFixed(4)},` +
      `${s.eff.toFixed(2)}%,` +
      `${s.trend.toFixed(4)},` +
      `${s.n}\r\n`;
  });
  out += "\r\n";

  // Section 3: Per-second debugging values
  out += "=== PER-SECOND DEBUG DATA ===\r\n";
  out +=
    "Second,Timestamp,NH3,CO2,CO,Alcohol,Temp,Humi,ADC,Vout,Rs,Ratio,dNH3,dCO2,dCO,dAlcohol\r\n";
  const d = session.data;
  for (let i = 0; i < d.ts.length; i++) {
    out +=
      `${i + 1},` +
      `"${d.ts[i]}",` +
      `${fv(d.nh3[i], 4)},` +
      `${fv(d.co2[i], 2)},` +
      `${fv(d.co[i], 4)},` +
      `${fv(d.alcohol[i], 4)},` +
      `${fv(d.temp[i], 2)},` +
      `${fv(d.humi[i], 2)},` +
      `${fv(d.adc[i], 2)},` +
      `${fv(d.vout[i], 5)},` +
      `${fv(d.rs[i], 5)},` +
      `${fv(d.ratio[i], 5)},` +
      `${fv(d.dN[i], 4)},` +
      `${fv(d.dC[i], 4)},` +
      `${fv(d.dCo[i], 4)},` +
      `${fv(d.dA[i], 4)}\r\n`;
  }
  out += "\r\n";

  // Section 4: Raw serial monitor log
  out += "=== SERIAL MONITOR LOG ===\r\n";
  out += "Timestamp,Debug_Line\r\n";
  for (let i = 0; i < session.debugLog.length; i++) {
    const entry = session.debugLog[i];
    out += `"${entry.t}","${entry.m.replace(/"/g, '""')}"\r\n`;
  }

  return BOM + out;
}

function fv(v: number | undefined | null, digits: number): string {
  if (v == null || isNaN(v)) return "";
  return v.toFixed(digits);
}

// Trigger a file download (client-side)
export function downloadFile(content: string, filename: string, mime: string) {
  const blob = new Blob([content], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.style.display = "none";
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  setTimeout(() => {
    document.body.removeChild(a);
    URL.revokeObjectURL(url);
  }, 500);
}

export function downloadDataURL(dataUrl: string, filename: string) {
  const a = document.createElement("a");
  a.style.display = "none";
  a.href = dataUrl;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  setTimeout(() => {
    document.body.removeChild(a);
  }, 500);
}

export function downloadBlob(blob: Blob, filename: string) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.style.display = "none";
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  setTimeout(() => {
    document.body.removeChild(a);
    URL.revokeObjectURL(url);
  }, 500);
}
