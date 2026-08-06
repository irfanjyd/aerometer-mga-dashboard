// Stable dashboard - redirects to standalone HTML that doesn't crash server
// The HTML dashboard has all features: chart, NH3, temp, humi, AI analysis, downloads
import { redirect } from "next/navigation";

export default function Home() {
  redirect("/aerometer-v18.html");
}
