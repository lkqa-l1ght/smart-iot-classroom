// ============================================================================
// BẢNG GIÁM SÁT 4 CẢM BIẾN (NHIỆT ĐỘ, ĐỘ ẨM, ÁNH SÁNG, ÂM THANH) & CẢNH BÁO NGƯỠNG
// ============================================================================
import { lazy, Suspense, useState } from "react";
import { HISTORY_LIMIT, HISTORY_RANGES, sampleTime, useSensors, valueFormat } from "./sensors";
import type { Metric, Minutes, SensorReading } from "./sensors";
import type { Thresholds } from "./Automation";

const METRICS: { id: Metric; label: string; unit: string; color: string }[] = [
  { id: "temperature", label: "Nhiệt độ", unit: "°C", color: "#ffc18d" },
  { id: "humidity", label: "Độ ẩm", unit: "%", color: "#95caff" },
  { id: "light", label: "Ánh sáng", unit: "lux", color: "#98dec3" },
  { id: "mic_dbfs", label: "Âm thanh", unit: "dBFS", color: "#d4b4ff" },
];

const SensorHistoryChart = lazy(() => import("./SensorHistoryChart"));

type Props = {
  sample: SensorReading | null;
  live: boolean;
  online: boolean;
  settings: Thresholds | null;
  sensors?: { climate_ok: boolean; light_ok: boolean } | null;
};

// Component hiển thị 4 thẻ thông số hiện tại, cảnh báo vượt ngưỡng và khung biểu đồ lịch sử.
export function SensorDashboard({ sample, live, online, settings, sensors }: Props) {
  const [metric, setMetric] = useState<Metric>("temperature");
  const [minutes, setMinutes] = useState<Minutes>(15);
  const { latest, latestStatus, samples, historyStatus, now } = useSensors(sample, live, minutes);
  const active = METRICS.find(({ id }) => id === metric) ?? METRICS[0];
  const stale = latest && (!online || now - latest.received_at > 20);
  const pointCount = samples.filter(row => row[metric] != null).length;
  const warnings: string[] = [];
  if (sensors && !sensors.climate_ok) warnings.push("Chưa đọc được AHT20.");
  if (sensors && !sensors.light_ok) warnings.push("Chưa đọc được TEMT6000.");
  if (settings && latest && !stale && sensors?.climate_ok && sensors.light_ok) {
    if (latest.temperature > settings.temperature_threshold) {
      warnings.push(`Nhiệt độ vượt ${settings.temperature_threshold} °C.`);
    }
    if (latest.light < settings.light_threshold) {
      warnings.push(`Ánh sáng dưới ${settings.light_threshold} lux.`);
    }
  }

  return (
    <section className="sensor-dashboard" aria-labelledby="sensor-heading">
      <div className="section-bar">
        <h2 id="sensor-heading">Môi trường phòng học</h2>
        {latest && (
          <p className="sample-time">
            {stale ? "Lần cuối" : "Mẫu mới nhất"} · {sampleTime.format(latest.timestamp * 1000)}
            {latest.timestamp_source === "server" && " · Giờ máy chủ"}
          </p>
        )}
      </div>
      {warnings.length > 0 && <p className="sensor-alert" role="alert">{warnings.join(" ")}</p>}
      <div className="metric-grid">
        {METRICS.map(({ id, label, unit, color }) => (
          <article className="metric-card" key={id}>
            <h3><span style={{ backgroundColor: color }} aria-hidden="true" />{label}</h3>
            <p className="metric-value">
              {latest?.[id] != null ? valueFormat.format(latest[id]) : "—"} <span>{unit}</span>
            </p>
          </article>
        ))}
      </div>
      <p className="history-caption">
        {latest?.mic_dbfs == null ? "Chưa có dữ liệu mic." :
          "Mic hiển thị mức RMS cao nhất trong 5 giây. Càng gần 0 dBFS, tín hiệu càng mạnh."}
      </p>
      {latestStatus === "error" && (
        <p className="sensor-message" role="status">Chưa tải được số đo mới nhất từ backend.</p>
      )}
      {!latest && latestStatus !== "error" && (
        <p className="sensor-message" role="status">
          {latestStatus === "loading" ? "Đang tải số đo…" : "Chưa có số đo do ESP32 gửi."}
        </p>
      )}

      <section className="history-panel" aria-labelledby="history-heading">
        <div className="history-header">
          <h3 id="history-heading">Lịch sử số đo</h3>
          <label className="history-range">
            Khoảng thời gian
            <select value={minutes} onChange={(event) => {
              const range = HISTORY_RANGES.find((option) => String(option) === event.currentTarget.value);
              if (range) setMinutes(range);
            }}>
              {HISTORY_RANGES.map((option) => <option key={option} value={option}>{option} phút</option>)}
            </select>
          </label>
        </div>
        <div className="metric-options" role="group" aria-label="Đại lượng trên biểu đồ">
          {METRICS.map(({ id, label }) => (
            <button type="button" key={id} aria-pressed={id === metric} onClick={() => setMetric(id)}>
              {label}
            </button>
          ))}
        </div>
        {historyStatus === "error" && (
          <p className="sensor-message" role="status">Chưa tải được lịch sử từ backend.</p>
        )}
        {historyStatus !== "loading" && pointCount > 0 ? (
          <>
            <div className="history-plot" aria-label={`${active.label} trong ${minutes} phút gần nhất`}>
              <Suspense fallback={<p className="history-empty" role="status">Đang mở biểu đồ…</p>}>
                <SensorHistoryChart samples={samples} metric={active} start={now - minutes * 60} end={now} />
              </Suspense>
            </div>
            <p className="history-caption">
              {active.label} ({active.unit}) · {pointCount} mẫu{pointCount === HISTORY_LIMIT && " gần nhất"}
            </p>
          </>
        ) : (
          <p className="history-empty" role="status">
            {historyStatus === "loading" ? "Đang tải lịch sử…"
              : historyStatus === "error" ? "Đang chờ kết nối để tải lại."
                : "Không có mẫu trong khoảng thời gian này."}
          </p>
        )}
      </section>
    </section>
  );
}
