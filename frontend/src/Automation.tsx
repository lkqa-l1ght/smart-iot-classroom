// ============================================================================
// KHUNG CẤU HÌNH TỰ ĐỘNG: CHUYỂN CHẾ ĐỘ AUTO/MANUAL & CHỈNH NGƯỠNG NHIỆT ĐỘ / ÁNH SÁNG
// ============================================================================
import { useState } from "react";

export type Thresholds = {
  version: number;
  temperature_threshold: number;
  light_threshold: number;
};

type Props = {
  settings: Thresholds | null;
  mode?: "AUTO" | "MANUAL";
  pending: string | null;
  send: (id: "mode" | "thresholds", body: object) => Promise<boolean>;
};

export function Automation({ settings, mode, pending, send }: Props) {
  const [draft, setDraft] = useState<{ temperature: string; light: string } | null>(null);
  const values = draft ?? {
    temperature: settings ? String(settings.temperature_threshold) : "",
    light: settings ? String(settings.light_threshold) : "",
  };
  const disabled = !mode || !!pending || !settings;
  return (
    <section className="automation" aria-label="Cấu hình tự động">
      <div className="mode-row">
        <strong>Chế độ vận hành</strong>
        <div className="metric-options">
          {(["MANUAL", "AUTO"] as const).map((option) => (
            <button key={option} type="button" disabled={disabled || option === mode}
              aria-pressed={mode === option} onClick={() => void send("mode", { mode: option })}>
              {option}
            </button>
          ))}
        </div>
      </div>
      <form onSubmit={async (event) => {
        event.preventDefault();
        if (disabled) return;
        const saved = await send("thresholds", {
          temperature_threshold: Number(values.temperature),
          light_threshold: Number(values.light),
        });
        if (saved) setDraft(null);
      }}>
        <label>Bật quạt khi trên (°C)
          <input required type="number" min="-38" max="80" step="any" disabled={disabled}
            value={values.temperature} onChange={(e) => setDraft({ ...values, temperature: e.target.value })} />
        </label>
        <label>Bật đèn khi dưới (lux)
          <input required type="number" min="0" max="54512" step="any" disabled={disabled}
            value={values.light} onChange={(e) => setDraft({ ...values, light: e.target.value })} />
        </label>
        <button disabled={disabled}>Lưu ngưỡng</button>
      </form>
      <p role="status">{pending === "mode" || pending === "thresholds" ? "Đang chờ ESP32 xác nhận…"
        : !settings ? "Đang chờ cấu hình từ backend."
        : "Trong AUTO, quạt tắt khi nhiệt độ thấp hơn ngưỡng 2 °C và đèn tắt khi độ sáng cao hơn ngưỡng 100 lux."}</p>
    </section>
  );
}
