// ============================================================================
// HOOK LẤY DỮ LIỆU CẢM BIẾN MỚI NHẤT & LỊCH SỬ TỪ BACKEND (/api/sensors/*)
// ============================================================================
import { useEffect, useState } from "react";

export type Metric = "temperature" | "humidity" | "light" | "mic_dbfs";

export type SensorReading = Record<Exclude<Metric, "mic_dbfs">, number> & {
  mic_dbfs: number | null;
  device_id: string;
  boot_id: string;
  seq: number;
  timestamp: number;
  timestamp_source: "device" | "server";
  received_at: number;
};

export const HISTORY_LIMIT = 1000;
export const HISTORY_RANGES = [15, 30, 60] as const;
export type Minutes = typeof HISTORY_RANGES[number];

const MAX_RANGE_SECONDS = Math.max(...HISTORY_RANGES) * 60;
const unixNow = () => Math.floor(Date.now() / 1000);
export const valueFormat = new Intl.NumberFormat("vi-VN", { maximumFractionDigits: 1 });
export const sampleTime = new Intl.DateTimeFormat("vi-VN", {
  hour: "2-digit", minute: "2-digit", second: "2-digit",
});

function mergeHistory(previous: SensorReading[], incoming: SensorReading[]) {
  const cutoff = unixNow() - MAX_RANGE_SECONDS;
  const unique = new Map<string, SensorReading>();
  for (const reading of [...previous, ...incoming]) {
    if (reading.timestamp >= cutoff) {
      unique.set(`${reading.device_id}/${reading.boot_id}/${reading.seq}`, reading);
    }
  }
  return [...unique.values()]
    .sort((left, right) => left.timestamp - right.timestamp || left.received_at - right.received_at)
    .slice(-HISTORY_LIMIT);
}

type ReadStatus = "loading" | "ready" | "error";

// Hook quản lý mẫu đo hiện tại và danh sách mẫu lịch sử (tự gộp mẫu real-time từ WebSocket).
export function useSensors(sample: SensorReading | null, live: boolean, minutes: Minutes) {
  const [latest, setLatest] = useState<SensorReading | null>(null);
  const [samples, setSamples] = useState<SensorReading[]>([]);
  const [latestStatus, setLatestStatus] = useState<ReadStatus>("loading");
  const [historyStatus, setHistoryStatus] = useState<{ minutes: Minutes; status: ReadStatus }>({
    minutes, status: "loading",
  });
  const [now, setNow] = useState(unixNow);

  useEffect(() => {
    const timer = window.setInterval(() => setNow(unixNow()), 2000);
    return () => window.clearInterval(timer);
  }, []);

  useEffect(() => {
    if (!sample) return;
    setLatest((previous) => previous && previous.received_at > sample.received_at ? previous : sample);
    setSamples((previous) => mergeHistory(previous, [sample]));
    setLatestStatus("ready");
    setNow(unixNow());
  }, [sample]);

  useEffect(() => {
    const abort = new AbortController();
    let running = false;

    async function readLatest(signal: AbortSignal) {
      try {
        const response = await fetch("/api/sensors/latest", { signal, cache: "no-store" });
        if (!response.ok && response.status !== 404) throw new Error("Latest reading unavailable");
        const reading: SensorReading | null = response.ok ? await response.json() : null;
        if (!abort.signal.aborted) {
          if (reading) {
            setLatest((previous) => previous && previous.received_at > reading.received_at
              ? previous : reading);
          }
          setLatestStatus("ready");
        }
      } catch {
        if (!abort.signal.aborted) setLatestStatus("error");
      }
    }

    async function readHistory(end: number, signal: AbortSignal) {
      const query = new URLSearchParams({
        start: String(end - minutes * 60), end: String(end), limit: String(HISTORY_LIMIT),
      });
      try {
        const response = await fetch(`/api/sensors/history?${query}`, { signal, cache: "no-store" });
        if (!response.ok) throw new Error("History unavailable");
        const rows: SensorReading[] = await response.json();
        if (!abort.signal.aborted) {
          setSamples((previous) => mergeHistory(previous, rows));
          setHistoryStatus({ minutes, status: "ready" });
        }
      } catch {
        if (!abort.signal.aborted) setHistoryStatus({ minutes, status: "error" });
      }
    }

    async function refresh() {
      if (running) return;
      running = true;
      const signal = AbortSignal.any([abort.signal, AbortSignal.timeout(8000)]);
      try {
        await Promise.all([readLatest(signal), readHistory(unixNow(), signal)]);
      } finally {
        running = false;
      }
    }

    void refresh();
    const timer = window.setInterval(refresh, live ? 30000 : 5000);
    return () => {
      abort.abort();
      window.clearInterval(timer);
    };
  }, [minutes, live]);

  return {
    latest, latestStatus, now,
    samples: samples.filter(({ timestamp }) => timestamp >= now - minutes * 60 && timestamp <= now),
    historyStatus: historyStatus.minutes === minutes ? historyStatus.status : "loading",
  };
}
