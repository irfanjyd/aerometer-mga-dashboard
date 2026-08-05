// Aerometer MGA - Type definitions

export type GasKey = "nh3" | "co2" | "co" | "alcohol";

export interface SensorReading {
  nh3: number;
  co2: number;
  co: number;
  alcohol: number;
  temp: number;
  humi: number;
  adc: number;
  vout: number;
  rs: number;
  ratio: number;
  delta: {
    nh3: number;
    co2: number;
    co: number;
    alcohol: number;
  };
}

export interface GasStats {
  peak: number;
  min: number;
  mean: number;
  stdDev: number;
  cv: number; // coefficient of variation %
  start: number;
  now: number;
  delta: number;
  eff: number; // efficiency %
  trend: number;
  n: number;
}

export interface DebugEntry {
  t: string;
  m: string;
}

export interface MeasurementData {
  ts: string[];
  nh3: number[];
  co2: number[];
  co: number[];
  alcohol: number[];
  temp: number[];
  humi: number[];
  adc: number[];
  vout: number[];
  rs: number[];
  ratio: number[];
  dN: number[];
  dC: number[];
  dCo: number[];
  dA: number[];
}

export interface MeasurementSession {
  id: string;
  startTime: string;
  endTime: string;
  durationSec: number;
  gases: GasKey[];
  primaryGas: GasKey;
  data: MeasurementData;
  debugLog: DebugEntry[];
  stats: Record<GasKey, GasStats>;
  aiAnalysis?: AIAnalysisResult;
}

export interface AIImageAnalysis {
  title: string;
  caption: string;
  formula: string;
  insight: string;
}

export interface AIAnalysisResult {
  overallSummary: string;
  keyFindings: string[];
  images: AIImageAnalysis[];
  generatedAt: string;
}

export const GAS_CONFIG: Record<
  GasKey,
  { name: string; ideal: number; normal: number; danger: number; color: string; label: string }
> = {
  nh3: { name: "NH₃", ideal: 5, normal: 25, danger: 50, color: "#00e676", label: "NH₃ Ammonia" },
  co2: { name: "CO₂", ideal: 800, normal: 1500, danger: 5000, color: "#448aff", label: "CO₂" },
  co: { name: "CO", ideal: 9, normal: 35, danger: 100, color: "#ffab00", label: "CO" },
  alcohol: {
    name: "Alcohol",
    ideal: 1.5,
    normal: 10,
    danger: 50,
    color: "#18ffff",
    label: "Alcohol",
  },
};

export const GAS_KEYS: GasKey[] = ["nh3", "co2", "co", "alcohol"];

export function emptyStats(): GasStats {
  return {
    peak: 0,
    min: Infinity,
    mean: 0,
    stdDev: 0,
    cv: 0,
    start: 0,
    now: 0,
    delta: 0,
    eff: 0,
    trend: 0,
    n: 0,
  };
}

export function emptyMeasurementData(): MeasurementData {
  return {
    ts: [],
    nh3: [],
    co2: [],
    co: [],
    alcohol: [],
    temp: [],
    humi: [],
    adc: [],
    vout: [],
    rs: [],
    ratio: [],
    dN: [],
    dC: [],
    dCo: [],
    dA: [],
  };
}
