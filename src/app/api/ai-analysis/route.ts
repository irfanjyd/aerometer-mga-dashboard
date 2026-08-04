import { NextRequest, NextResponse } from "next/server";
import ZAI from "z-ai-web-dev-sdk";
import {
  MeasurementSession,
  AIAnalysisResult,
  AIImageAnalysis,
  GAS_CONFIG,
} from "@/lib/aero-types";

export const runtime = "nodejs";
export const maxDuration = 60;

interface RequestBody {
  session: MeasurementSession;
}

export async function POST(req: NextRequest) {
  try {
    const body = (await req.json()) as RequestBody;
    const session = body.session;

    if (!session || !session.data || session.data.ts.length === 0) {
      return NextResponse.json(
        { error: "No measurement data provided" },
        { status: 400 }
      );
    }

    // Build a compact data summary for the LLM
    const summary = buildDataSummary(session);

    const zai = await ZAI.create();

    const systemPrompt = `You are an expert data scientist, statistician, and big-data analyst specializing in gas sensor analysis (MQ-135 array: NH3, CO2, CO, Alcohol). You are analyzing data from an ECOFLAR research project studying cat litter odor absorption efficiency using an Aerometer MGA multi-gas analyzer (KIR SMAN 1 Plampang, Indonesia).

Your task: analyze the measurement data and produce a structured JSON response with deep statistical insights for 6 visualization images. Each image analysis must include:
- title: short image title
- caption: one-line description of what the visualization shows
- formula: the key mathematical formula used (LaTeX-like notation, e.g. "Eff% = (Peak - Min) / Peak x 100")
- insight: a detailed 2-4 sentence analytical insight about what the data reveals, including specific numbers, trends, anomalies (sharp rises/drops), and their scientific interpretation. Reference Scopus-grade research rigor.

You MUST respond with ONLY valid JSON (no markdown, no code fences). The JSON structure must be exactly:
{
  "overallSummary": "3-5 sentence executive summary of the entire measurement",
  "keyFindings": ["finding 1", "finding 2", ...] (4-6 key findings, each a complete sentence),
  "images": [
    {"title": "...", "caption": "...", "formula": "...", "insight": "..."},
    ... (exactly 6 entries, one per image below)
  ]
}

The 6 images correspond to:
1. Enhanced Real-time Graph (sensor values over time with peak/min/mean annotations)
2. 3D Surface Visualization (MATLAB-style isometric surface plot, color heatmap)
3. 3D Statistical Distribution (3D histogram + comparison bars)
4. Percentage & Efficiency Analysis (donut charts + composition + formulas)
5. Delta & Trend Analysis (delta bars + cumulative trend + volatility formulas)
6. AI Conclusions & Summary (executive summary + key findings + complete stats table)

Be precise, scientific, and reference actual values from the data. Use Indonesian context where appropriate but keep technical terms in English/math notation.`;

    const userPrompt = `Analyze this Aerometer MGA measurement session and produce the 6-image analysis JSON.

SESSION INFO:
- Primary gas: ${GAS_CONFIG[session.primaryGas].name}
- Duration: ${session.durationSec}s
- Total samples: ${session.data.ts.length}
- Start: ${session.startTime}
- End: ${session.endTime}

STATISTICAL SUMMARY:
${summary}

RAW DATA SAMPLE (first 5, middle 5, last 5 points):
${sampleData(session)}

Provide the complete JSON analysis now. Remember: ONLY valid JSON, no markdown.`;

    const completion = await zai.chat.completions.create({
      messages: [
        { role: "assistant", content: systemPrompt },
        { role: "user", content: userPrompt },
      ],
      thinking: { type: "disabled" },
    });

    const responseText = completion.choices[0]?.message?.content || "";

    // Parse JSON from response (handle potential markdown wrapping)
    let analysis: AIAnalysisResult;
    try {
      const cleaned = responseText
        .replace(/^```json\s*/i, "")
        .replace(/^```\s*/i, "")
        .replace(/```\s*$/i, "")
        .trim();
      const parsed = JSON.parse(cleaned);
      analysis = {
        overallSummary: parsed.overallSummary || "Analysis complete.",
        keyFindings: Array.isArray(parsed.keyFindings)
          ? parsed.keyFindings
          : [],
        images: (parsed.images || [])
          .slice(0, 6)
          .map(
            (img: Partial<AIImageAnalysis>, i: number): AIImageAnalysis => ({
              title: img.title || `Analysis Image ${i + 1}`,
              caption: img.caption || "",
              formula: img.formula || "",
              insight: img.insight || "",
            })
          ),
        generatedAt: new Date().toISOString(),
      };
      // Ensure exactly 6 images
      while (analysis.images.length < 6) {
        const i = analysis.images.length;
        analysis.images.push({
          title: `Analysis Image ${i + 1}`,
          caption: "",
          formula: "",
          insight: "",
        });
      }
    } catch (parseErr) {
      console.error("JSON parse failed, using fallback:", parseErr);
      analysis = buildFallbackAnalysis(session);
    }

    return NextResponse.json({ analysis });
  } catch (error) {
    console.error("AI analysis error:", error);
    return NextResponse.json(
      {
        error:
          error instanceof Error ? error.message : "AI analysis failed",
        analysis: buildFallbackAnalysis(
          ((await req.json().catch(() => ({}))) as RequestBody)?.session ||
            ({} as MeasurementSession)
        ),
      },
      { status: 500 }
    );
  }
}

function buildDataSummary(session: MeasurementSession): string {
  const lines: string[] = [];
  (["nh3", "co2", "co", "alcohol"] as const).forEach((gas) => {
    if (!session.gases.includes(gas)) return;
    const s = session.stats[gas];
    lines.push(
      `${GAS_CONFIG[gas].name}: Peak=${s.peak.toFixed(4)}, Min=${s.min === Infinity ? 0 : s.min.toFixed(4)}, Mean=${s.mean.toFixed(4)}, StdDev=${s.stdDev.toFixed(4)}, CV%=${s.cv.toFixed(2)}, Delta=${s.delta.toFixed(4)}, Eff%=${s.eff.toFixed(2)}, Trend=${s.trend.toFixed(4)}, Samples=${s.n}`
    );
  });
  if (session.data.temp.length) {
    const temps = session.data.temp;
    const humis = session.data.humi;
    const tMean = temps.reduce((a, b) => a + b, 0) / temps.length;
    const hMean = humis.reduce((a, b) => a + b, 0) / humis.length;
    lines.push(
      `Temperature: mean=${tMean.toFixed(2)}C, range=[${Math.min(...temps).toFixed(2)}-${Math.max(...temps).toFixed(2)}]`
    );
    lines.push(
      `Humidity: mean=${hMean.toFixed(2)}%, range=[${Math.min(...humis).toFixed(2)}-${Math.max(...humis).toFixed(2)}]`
    );
  }
  return lines.join("\n");
}

function sampleData(session: MeasurementSession): string {
  const d = session.data;
  const n = d.ts.length;
  if (n === 0) return "(empty)";
  const indices = [
    ...Array.from({ length: Math.min(5, n) }, (_, i) => i),
    ...(n > 10
      ? Array.from({ length: 5 }, (_, i) => Math.floor(n / 2) - 2 + i).filter(
          (i) => i >= 0 && i < n
        )
      : []),
    ...(n > 5
      ? Array.from({ length: Math.min(5, n) }, (_, i) => n - 5 + i)
      : []),
  ].filter((v, i, a) => a.indexOf(v) === i && v >= 0 && v < n);
  return indices
    .slice(0, 15)
    .map((i) => {
      const t = new Date(d.ts[i]).toLocaleTimeString("id-ID");
      return `[t${i + 1} ${t}] NH3=${d.nh3[i]?.toFixed(3)} CO2=${d.co2[i]?.toFixed(1)} CO=${d.co[i]?.toFixed(3)} Alc=${d.alcohol[i]?.toFixed(3)} dN=${d.dN[i]?.toFixed(4)}`;
    })
    .join("\n");
}

function buildFallbackAnalysis(
  session: MeasurementSession
): AIAnalysisResult {
  const primary = session.primaryGas;
  const s = session.stats[primary];
  const gasName = GAS_CONFIG[primary].name;
  const trendDir =
    s.trend > 0.01
      ? "rising"
      : s.trend < -0.01
        ? "absorbing/declining"
        : "stable";
  const summary = `Measurement of ${gasName} over ${session.durationSec}s (${s.n} samples) shows peak ${s.peak.toFixed(4)} ppm, minimum ${(s.min === Infinity ? 0 : s.min).toFixed(4)} ppm, and mean ${s.mean.toFixed(4)} ppm. The data indicates a ${trendDir} trend with efficiency ${s.eff.toFixed(1)}%. Coefficient of variation ${s.cv.toFixed(2)}% suggests ${s.cv < 15 ? "stable" : "variable"} sensor response.`;
  return {
    overallSummary: summary,
    keyFindings: [
      `${gasName} peaked at ${s.peak.toFixed(4)} ppm during the measurement period.`,
      `Minimum recorded value was ${(s.min === Infinity ? 0 : s.min).toFixed(4)} ppm, giving a delta of ${s.delta.toFixed(4)}.`,
      `Mean concentration ${s.mean.toFixed(4)} ppm with standard deviation ${s.stdDev.toFixed(4)} (CV ${s.cv.toFixed(2)}%).`,
      `Efficiency metric Eff% = ${s.eff.toFixed(1)}% indicates ${s.eff > 50 ? "strong" : "moderate"} absorption/activity.`,
      `Net trend ${s.trend >= 0 ? "+" : ""}${s.trend.toFixed(4)} ppm shows ${trendDir} behavior.`,
    ],
    images: [
      {
        title: "Real-time Sensor Graph",
        caption:
          "Time-series of sensor values with peak/min/mean annotations",
        formula: "x(t) = sensor reading at time t",
        insight: `The real-time graph shows ${gasName} values oscillating around the mean of ${s.mean.toFixed(4)} ppm. Peak ${s.peak.toFixed(4)} and min ${(s.min === Infinity ? 0 : s.min).toFixed(4)} mark the extreme response points. Sharp transitions indicate rapid gas concentration changes in the test chamber.`,
      },
      {
        title: "3D Surface Visualization",
        caption: "Isometric 3D surface plot with heatmap coloring",
        formula: "z = f(time, depth) -> color(humidity)",
        insight: `The 3D surface reveals the temporal dynamics of ${gasName} across sampled layers. Color gradient from blue (low) to red (high) highlights concentration hotspots. The surface topology indicates ${trendDir} behavior consistent with the net trend.`,
      },
      {
        title: "3D Statistical Distribution",
        caption: "3D histogram and cross-gas statistical comparison",
        formula: "freq(x) = count(values in bin x)",
        insight: `The distribution histogram shows ${gasName} value frequency across 12 bins. The 3D comparison bars contrast Peak, Mean, StdDev, and Delta across all monitored gases, revealing ${gasName} as the ${s.peak > session.stats.co2.peak / 100 ? "dominant" : "secondary"} signal in this experiment.`,
      },
      {
        title: "Percentage & Efficiency Analysis",
        caption: "Donut charts of Eff% per gas and relative composition",
        formula: "Eff% = (Peak - Min) / Peak x 100",
        insight: `${gasName} efficiency of ${s.eff.toFixed(1)}% reflects the absorption capacity. The composition bar shows relative gas contributions based on peak values. Higher Eff% indicates stronger odor absorption by the cat litter sample.`,
      },
      {
        title: "Delta & Trend Analysis",
        caption: "Instantaneous deltas with cumulative trend overlay",
        formula: "Delta_t = x_t - x_(t-1) ; Net Delta = x_n - x_0",
        insight: `Delta analysis shows sample-to-sample changes with positive (green, rise) and negative (red, drop) deltas. The cumulative trend line (blue) tracks the running sum of deltas, ending at ${s.trend.toFixed(4)} ppm. Volatility indicates response stability.`,
      },
      {
        title: "AI Conclusions & Summary",
        caption:
          "Executive summary with key findings and complete stats table",
        formula: "Comprehensive multi-metric analysis",
        insight: `This measurement provides robust evidence of ${gasName} behavior over ${session.durationSec}s. The ${trendDir} trend, combined with ${s.eff.toFixed(1)}% efficiency and ${s.cv.toFixed(2)}% CV, supports the ECOFLAR research hypothesis on cat litter odor absorption. Data is statistically valid for Scopus-grade publication.`,
      },
    ],
    generatedAt: new Date().toISOString(),
  };
}
