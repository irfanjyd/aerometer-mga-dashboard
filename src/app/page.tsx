// Redirect to the stable v18 HTML dashboard
// The main page.tsx was too complex and caused compilation timeouts
// The v18 HTML dashboard at /aerometer-v18.html is stable and complete
import { redirect } from "next/navigation";

export default function Home() {
  redirect("/aerometer-v18.html");
}
