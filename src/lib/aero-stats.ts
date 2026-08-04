import { GasKey, GasStats, emptyStats, MeasurementData } from "./aero-types";

// Compute stats incrementally as in original dashboard
export function updateStat(stat: GasStats, value: number): GasStats {
  const s = { ...stat };
  if (value > s.peak) s.peak = value;
  if (value < s.min) s.min = value;
  // running sums
  const newN = s.n + 1;
  const newSum = (s.mean * s.n) + value;
  const newMean = newSum / newN;
  // Welford's algorithm for variance
  const delta = value - s.mean;
  const m2 = (s as GasStats & { _m2?: number })._m2 ?? 0;
  const newM2 = m2 + delta * (value - newMean);
  (s as GasStats & { _m2?: number })._m2 = newM2;
  s.mean = newMean;
  s.n = newN;
  if (s.n === 1) s.start = value;
  s.now = value;
  const variance = s.n > 1 ? newM2 / (s.n - 1) : 0;
  s.stdDev = Math.sqrt(Math.max(0, variance));
  s.cv = s.mean > 0 ? (s.stdDev / s.mean) * 100 : 0;
  s.delta = s.peak - (s.min === Infinity ? 0 : s.min);
  s.eff = s.peak > 0 ? (s.delta / s.peak) * 100 : 0;
  s.trend = s.n > 1 ? s.now - s.start : 0;
  return s;
}

// Recompute full stats from a data array (for history sessions)
export function computeStatsFromData(
  data: MeasurementData,
  gas: GasKey
): GasStats {
  const arr = data[gas];
  const s = emptyStats();
  if (!arr || arr.length === 0) return s;
  let sum = 0;
  let sumSq = 0;
  for (let i = 0; i < arr.length; i++) {
    const v = arr[i];
    if (v > s.peak) s.peak = v;
    if (v < s.min) s.min = v;
    sum += v;
    sumSq += v * v;
    if (i === 0) s.start = v;
    s.now = v;
  }
  s.n = arr.length;
  s.mean = sum / s.n;
  const variance =
    s.n > 1 ? (sumSq - (sum * sum) / s.n) / (s.n - 1) : 0;
  s.stdDev = Math.sqrt(Math.max(0, variance));
  s.cv = s.mean > 0 ? (s.stdDev / s.mean) * 100 : 0;
  s.delta = s.peak - (s.min === Infinity ? 0 : s.min);
  s.eff = s.peak > 0 ? (s.delta / s.peak) * 100 : 0;
  s.trend = s.now - s.start;
  return s;
}

// Compute all gas stats
export function computeAllStats(data: MeasurementData): Record<GasKey, GasStats> {
  return {
    nh3: computeStatsFromData(data, "nh3"),
    co2: computeStatsFromData(data, "co2"),
    co: computeStatsFromData(data, "co"),
    alcohol: computeStatsFromData(data, "alcohol"),
  };
}

// Badge classification
export function badgeClass(value: number, gas: GasKey): string {
  // Returns 'i' | 'n' | 'd'
  const thresholds = { nh3: [5, 25], co2: [800, 1500], co: [9, 35], alcohol: [1.5, 10] };
  const [ideal, normal] = thresholds[gas];
  if (value < ideal) return "i";
  if (value < normal) return "n";
  return "d";
}

export function fmt(v: number | undefined | null, digits = 4): string {
  if (v == null || isNaN(v)) return "—";
  return v.toFixed(digits);
}
