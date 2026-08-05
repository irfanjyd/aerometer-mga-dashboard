import { MeasurementSession } from "./aero-types";

const STORAGE_KEY = "aerometer_history_v1";
const MAX_HISTORY = 5;

export function loadHistory(): MeasurementSession[] {
  if (typeof window === "undefined") return [];
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    return parsed as MeasurementSession[];
  } catch {
    return [];
  }
}

export function saveHistory(history: MeasurementSession[]) {
  if (typeof window === "undefined") return;
  try {
    // Enforce max 5 (FIFO - oldest removed first)
    const trimmed = history.slice(0, MAX_HISTORY);
    localStorage.setItem(STORAGE_KEY, JSON.stringify(trimmed));
  } catch (e) {
    console.error("Failed to save history:", e);
  }
}

export function addSessionToHistory(
  session: MeasurementSession
): MeasurementSession[] {
  const current = loadHistory();
  // New session at front, keep max 5
  const updated = [session, ...current].slice(0, MAX_HISTORY);
  saveHistory(updated);
  return updated;
}

export function updateSessionInHistory(
  session: MeasurementSession
): MeasurementSession[] {
  const current = loadHistory();
  const idx = current.findIndex((s) => s.id === session.id);
  if (idx >= 0) {
    current[idx] = session;
    saveHistory(current);
  }
  return current;
}

export function removeSessionFromHistory(id: string): MeasurementSession[] {
  const current = loadHistory();
  const updated = current.filter((s) => s.id !== id);
  saveHistory(updated);
  return updated;
}

export function clearHistory(): MeasurementSession[] {
  if (typeof window !== "undefined") {
    localStorage.removeItem(STORAGE_KEY);
  }
  return [];
}

export function generateSessionId(): string {
  return `sess_${Date.now()}_${Math.random().toString(36).slice(2, 8)}`;
}
