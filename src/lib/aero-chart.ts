// Chart data processing utilities
// LTTB (Largest Triangle Three Buckets) downsampling + smoothing
// Preserves visual trend while reducing point count for long durations

export interface Point {
  x: number; // index
  y: number | null;
}

/**
 * Largest Triangle Three Buckets (LTTB) downsampling algorithm.
 * Reduces n data points to threshold points while preserving visual shape/trend.
 * Reference: Sveinn Steinarsson, "Downsampling Time Series for Visual Representation"
 *
 * @param data Array of (x, y) points
 * @param threshold Target number of points (e.g. 200)
 * @returns Downsampled array preserving trend
 */
export function lttbDownsample(
  data: Point[],
  threshold: number
): Point[] {
  if (data.length <= threshold || threshold <= 2) {
    return data;
  }

  const sampled: Point[] = [];
  const bucketSize = (data.length - 2) / (threshold - 2);

  let a = 0; // initial point
  sampled.push(data[a]); // always keep first point

  for (let i = 0; i < threshold - 2; i++) {
    const rangeStart = Math.floor((i + 1) * bucketSize) + 1;
    const rangeEnd = Math.floor((i + 2) * bucketSize) + 1;
    const avgRangeStart = rangeStart;
    const avgRangeEnd = Math.min(rangeEnd, data.length);

    // Calculate average point of next bucket
    let avgX = 0;
    let avgY = 0;
    let count = 0;
    for (let j = avgRangeStart; j < avgRangeEnd; j++) {
      if (data[j].y != null) {
        avgX += j;
        avgY += data[j].y as number;
        count++;
      }
    }
    avgX = count > 0 ? avgX / count : avgRangeStart;
    avgY = count > 0 ? avgY / count : 0;

    // Find the point in current bucket that forms the largest triangle
    const range = Math.floor(i * bucketSize) + 1;
    const nextRange = Math.floor((i + 1) * bucketSize) + 1;
    let maxArea = -1;
    let maxAreaIdx = range;
    const pointAX = a;
    const pointAY = data[a].y ?? 0;

    for (let j = range; j < nextRange && j < data.length; j++) {
      const pointY = data[j].y ?? 0;
      // Triangle area = |((x2-x1)*(y3-y1) - (x3-x1)*(y2-y1))| / 2
      const area =
        Math.abs(
          (pointAX - avgX) * (pointY - pointAY) -
            (pointAX - j) * (avgY - pointAY)
        ) * 0.5;
      if (area > maxArea) {
        maxArea = area;
        maxAreaIdx = j;
      }
    }

    sampled.push(data[maxAreaIdx]);
    a = maxAreaIdx;
  }

  // Always keep last point
  sampled.push(data[data.length - 1]);
  return sampled;
}

/**
 * Exponential Moving Average smoothing.
 * Reduces noise while preserving trend direction.
 */
export function emaSmooth(
  data: number[],
  alpha: number = 0.3
): number[] {
  if (data.length === 0) return [];
  const result: number[] = [data[0]];
  for (let i = 1; i < data.length; i++) {
    result.push(alpha * data[i] + (1 - alpha) * result[i - 1]);
  }
  return result;
}

/**
 * Simple moving average smoothing.
 */
export function smaSmooth(
  data: number[],
  windowSize: number = 5
): number[] {
  if (data.length === 0) return [];
  const result: number[] = [];
  const half = Math.floor(windowSize / 2);
  for (let i = 0; i < data.length; i++) {
    let sum = 0;
    let count = 0;
    for (let j = Math.max(0, i - half); j <= Math.min(data.length - 1, i + half); j++) {
      sum += data[j];
      count++;
    }
    result.push(sum / count);
  }
  return result;
}

/**
 * Downsample an array of values to target length using LTTB.
 * Returns both the downsampled values and their original indices.
 */
export function downsampleValues(
  values: number[],
  threshold: number
): { values: number[]; indices: number[] } {
  const points: Point[] = values.map((v, i) => ({ x: i, y: v }));
  const sampled = lttbDownsample(points, threshold);
  return {
    values: sampled.map((p) => p.y as number),
    indices: sampled.map((p) => p.x),
  };
}

/**
 * Downsample multiple correlated arrays (same indices) to target length.
 * Uses LTTB on the first array, then samples all arrays at the same indices.
 */
export function downsampleMultiSeries(
  series: { values: number[]; visible: boolean }[],
  threshold: number
): number[][] {
  const len = Math.max(...series.map((s) => s.values.length), 0);
  if (len === 0) return series.map(() => []);
  if (len <= threshold) return series.map((s) => s.values);

  // Find first visible series to use as reference for LTTB
  let refIdx = series.findIndex((s) => s.visible && s.values.length > 0);
  if (refIdx < 0) refIdx = 0;
  const refValues = series[refIdx].values;

  // Build points from reference
  const points: Point[] = refValues.map((v, i) => ({ x: i, y: v }));
  const sampled = lttbDownsample(points, threshold);
  const indices = sampled.map((p) => p.x);

  // Sample all series at same indices
  return series.map((s) => {
    if (s.values.length === 0) return [];
    return indices.map((i) => s.values[i] ?? null).filter((v) => v != null) as number[];
  });
}
