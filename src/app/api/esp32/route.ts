import { NextRequest, NextResponse } from "next/server";

export const runtime = "nodejs";
export const dynamic = "force-dynamic";

// Proxy API to ESP32 — avoids CORS issues completely
// Dashboard calls /api/esp32?ip=172.20.10.2&path=/data
// This route fetches from ESP32 server-side and returns the response

export async function GET(req: NextRequest) {
  const { searchParams } = new URL(req.url);
  const ip = searchParams.get("ip");
  const path = searchParams.get("path") || "/data";

  if (!ip) {
    return NextResponse.json(
      { error: "Missing IP parameter" },
      { status: 400 }
    );
  }

  // Validate IP format (basic security)
  const ipRegex = /^(\d{1,3}\.){3}\d{1,3}$/;
  if (!ipRegex.test(ip)) {
    return NextResponse.json(
      { error: "Invalid IP format" },
      { status: 400 }
    );
  }

  const url = `http://${ip}${path}`;

  try {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 5000);

    const res = await fetch(url, {
      signal: controller.signal,
      headers: {
        "Accept": "application/json",
        "User-Agent": "Aerometer-Dashboard/1.0",
      },
    });

    clearTimeout(timeout);

    if (!res.ok) {
      return NextResponse.json(
        { error: `ESP32 returned ${res.status}` },
        { status: 502 }
      );
    }

    const contentType = res.headers.get("content-type") || "";

    if (contentType.includes("application/json")) {
      const data = await res.json();
      return NextResponse.json(data, {
        headers: {
          "Cache-Control": "no-store",
          "Access-Control-Allow-Origin": "*",
        },
      });
    } else {
      const text = await res.text();
      return new NextResponse(text, {
        status: 200,
        headers: {
          "Content-Type": contentType || "text/plain",
          "Cache-Control": "no-store",
          "Access-Control-Allow-Origin": "*",
        },
      });
    }
  } catch (error) {
    const errMsg = error instanceof Error ? error.message : "Unknown error";
    console.error("ESP32 proxy error:", errMsg);
    return NextResponse.json(
      {
        error: `Cannot connect to ESP32 at ${ip}: ${errMsg}`,
        connected: false,
      },
      { status: 504 }
    );
  }
}
