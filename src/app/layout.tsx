import type { Metadata } from "next";
import { Inter, Orbitron, JetBrains_Mono } from "next/font/google";
import "./globals.css";
import "./dashboard.css";
import { Toaster } from "@/components/ui/toaster";

const inter = Inter({
  variable: "--font-inter",
  subsets: ["latin"],
  weight: ["300", "400", "600", "700"],
});

const orbitron = Orbitron({
  variable: "--font-orbitron",
  subsets: ["latin"],
  weight: ["400", "700", "900"],
});

const jetbrainsMono = JetBrains_Mono({
  variable: "--font-jetbrains",
  subsets: ["latin"],
  weight: ["400", "700"],
});

export const metadata: Metadata = {
  title: "Aerometer MGA - Multi-Gas Analyzer | KIR SMAN 1 Plampang",
  description:
    "Real-time multi-gas analyzer dashboard for cat litter odor absorption efficiency study. MQ-135 sensor array with AI-powered analysis.",
  keywords: [
    "Aerometer",
    "MGA",
    "Multi-Gas Analyzer",
    "MQ-135",
    "NH3",
    "CO2",
    "Gas Monitoring",
    "KIR",
    "ECOFLAR",
  ],
  authors: [{ name: "KIR SMAN 1 Plampang" }],
};

export default function RootLayout({
  children,
}: Readonly<{
  children: React.ReactNode;
}>) {
  return (
    <html lang="id" suppressHydrationWarning>
      <body
        className={`${inter.variable} ${orbitron.variable} ${jetbrainsMono.variable}`}
        style={{ background: "#060d1f", color: "#e8ecf1" }}
      >
        {children}
        <Toaster />
      </body>
    </html>
  );
}
