// ============================================================================
// GIAO DIỆN CHÍNH DASHBOARD PHÒNG HỌC THÔNG MINH (REACT + WEBSOCKET)
// - Đồng bộ trạng thái ESP32 & số đo cảm biến thời gian thực qua WebSocket (/ws/realtime).
// - Hiển thị khu vực cảm biến, nút điều khiển giọng nói, cấu hình AUTO/MANUAL và bật/tắt thiết bị.
// ============================================================================
import { StrictMode, useEffect, useRef, useState } from "react";
import { createRoot } from "react-dom/client";
import { SensorDashboard } from "./SensorDashboard";
import { Automation, type Thresholds } from "./Automation";
import { VoiceControl } from "./VoiceControl";
import type { SensorReading } from "./sensors";
import "./styles.css";

type Actuator = "led" | "fan";
type Action = Actuator | "mode" | "thresholds";
type DeviceState = {
  led: boolean;
  fan: boolean;
  mode: "MANUAL" | "AUTO";
  settings_version: number;
  settings_synced: boolean;
  climate_ok: boolean;
  light_ok: boolean;
  yellow_status?: "on" | "off" | "starting" | "normal" | "warning" | "sensor_error" | "unknown";
  received_at: number;
};
type Snapshot = {
  device_id: string;
  online: boolean;
  state_current: boolean;
  state: DeviceState | null;
};
type Feedback = { tone: "success" | "error"; text: string };

const controls: { id: Actuator; title: string; channel: string }[] = [
  { id: "led", title: "Đèn trắng", channel: "GPIO 25" },
  { id: "fan", title: "Quạt", channel: "GPIO 26" },
];
const timeFormat = new Intl.DateTimeFormat("vi-VN", {
  hour: "2-digit", minute: "2-digit", second: "2-digit",
});

// ======================== 1. HOOK ĐỒNG BỘ TRẠNG THÁI ESP32 (HTTP + WEBSOCKET) ========================
function useDevice() {
  const [snapshot, setSnapshot] = useState<Snapshot | null>(null);
  const [apiUnavailable, setApiUnavailable] = useState(false);
  const [live, setLive] = useState(false);
  const [sample, setSample] = useState<SensorReading | null>(null);
  const refresh = useRef<() => Promise<void>>(async () => {});

  useEffect(() => {
    const abort = new AbortController();
    let request: Promise<void> | null = null;
    let refreshAgain = false;
    let socket: WebSocket | undefined;
    let reconnect: number | undefined;

    function readState() {
      if (request) {
        refreshAgain = true;
        return request;
      }
      request = (async () => {
        do {
          refreshAgain = false;
          try {
            const response = await fetch("/api/devices/state", {
              cache: "no-store",
              signal: AbortSignal.any([abort.signal, AbortSignal.timeout(8000)]),
            });
            if (!response.ok) throw new Error("Không đọc được trạng thái.");
            const next: Snapshot = await response.json();
            if (!abort.signal.aborted) {
              setSnapshot(next);
              setApiUnavailable(false);
            }
          } catch {
            if (!abort.signal.aborted) setApiUnavailable(true);
          }
        } while (refreshAgain && !abort.signal.aborted);
      })().finally(() => { request = null; });
      return request;
    }

    function connect() {
      const url = new URL("/ws/realtime", window.location.href);
      url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
      const connection = new WebSocket(url);
      socket = connection;
      connection.onopen = () => {
        if (abort.signal.aborted) return;
        setLive(true);
        void readState();
      };
      connection.onmessage = ({ data }) => {
        const { type, data: payload } = JSON.parse(data) as { type: string; data: SensorReading };
        if (type === "state" || type === "status" || type === "mqtt") void readState();
        if (type === "telemetry") setSample(payload);
      };
      connection.onerror = () => connection.close();
      connection.onclose = () => {
        if (abort.signal.aborted) return;
        setLive(false);
        void readState();
        reconnect = window.setTimeout(connect, 2000);
      };
    }

    refresh.current = readState;
    void readState();
    connect();
    const poll = window.setInterval(readState, 4000);
    return () => {
      abort.abort();
      socket?.close();
      window.clearTimeout(reconnect);
      window.clearInterval(poll);
    };
  }, []);

  return { snapshot, apiUnavailable, live, refresh, sample };
}

function App() {
  const { snapshot, apiUnavailable, live, refresh, sample } = useDevice();
  const [pending, setPending] = useState<Action | null>(null);
  const [settings, setSettings] = useState<Thresholds | null>(null);
  const [feedback, setFeedback] = useState<Feedback | null>(null);
  const activeRequest = useRef(false);
  const state = snapshot?.state;
  useEffect(() => {
    const abort = new AbortController();
    async function load() {
      try {
        const response = await fetch("/api/settings/thresholds", {
          signal: AbortSignal.any([abort.signal, AbortSignal.timeout(8000)]), cache: "no-store",
        });
        if (!response.ok) throw new Error();
        const values = await response.json();
        if (!abort.signal.aborted) setSettings(values);
      } catch {
        if (!abort.signal.aborted) setSettings(null);
      }
    }
    void load();
    const retry = window.setInterval(load, 15000);
    return () => {
      abort.abort();
      window.clearInterval(retry);
    };
  }, [state?.settings_version, state?.settings_synced]);
  const current = Boolean(snapshot?.state_current && !apiUnavailable);
  const online = Boolean(snapshot?.online && !apiUnavailable);
  const waiting = snapshot === null && !apiUnavailable;
  const available = current && state?.mode === "MANUAL";
  const connectionLabel = apiUnavailable ? "Mất kết nối API"
    : waiting ? "Đang kết nối" : online ? "ESP32 trực tuyến" : "ESP32 ngoại tuyến";
  const guidance = apiUnavailable ? "Kiểm tra tiến trình FastAPI."
    : waiting ? "Đang đọc trạng thái ESP32."
      : !online ? "Đang chờ ESP32 kết nối MQTT."
        : !current ? "Đang chờ trạng thái mới từ ESP32."
          : state?.mode === "AUTO" ? "ESP32 đang tự điều khiển. Chọn MANUAL để bật hoặc tắt từng thiết bị."
            : null;

  // ======================== 2. HÀM GỬI LỆNH ĐIỀU KHIỂN ĐÈN / QUẠT / CHẾ ĐỘ / NGƯỠNG ========================
  async function send(id: Action, body: object) {
    const actuator = id === "led" || id === "fan";
    if (activeRequest.current || !current || (actuator && !available)) return false;
    activeRequest.current = true;
    setPending(id);
    setFeedback(null);
    const title = controls.find((control) => control.id === id)?.title
      ?? (id === "mode" ? "chế độ" : "ngưỡng điều khiển");
    const path = id === "mode" ? "/api/devices/mode"
      : id === "thresholds" ? "/api/settings/thresholds" : "/api/devices/command";
    try {
      const response = await fetch(path, {
        method: actuator ? "POST" : "PUT",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(body),
        // A manual command may first wait for settings synchronization (two MQTT exchanges).
        signal: AbortSignal.timeout(30000),
      });
      const result = await response.json();
      if (!response.ok) {
        throw new Error(result.detail?.message ?? "Không gửi được lệnh tới ESP32.");
      }
      if (result.result !== "applied") throw new Error("ESP32 chưa xác nhận lệnh.");
      setFeedback({ tone: "success", text: `ESP32 đã xác nhận lệnh cho ${title.toLowerCase()}.` });
      return true;
    } catch (error) {
      setFeedback({
        tone: "error",
        text: error instanceof Error && error.name === "TimeoutError"
          ? "Hết thời gian chờ API. Kiểm tra trạng thái mới của ESP32 trước khi gửi lại lệnh."
          : error instanceof Error ? error.message : "Không thể hoàn thành lệnh.",
      });
      return false;
    } finally {
      await refresh.current();
      activeRequest.current = false;
      setPending(null);
    }
  }

  return (
    <div className="shell">
      <header className="topbar">
        <div className="brand">
          <span className="brand-mark" aria-hidden="true"><i /><i /><i /><i /></span>
          <span>Phòng học IoT</span>
        </div>
        <span className={`connection ${online ? "online" : ""}`} role="status">
          <i aria-hidden="true" />{connectionLabel}
        </span>
      </header>

      <main>
        <div className="intro">
          <div>
            <h1>Bảng điều khiển phòng học</h1>
            <p>Giám sát môi trường và điều khiển thiết bị qua ESP32.</p>
          </div>
          <span className="device-id">{snapshot?.device_id ?? "ESP32"}</span>
        </div>

        <section className="session" aria-label="Thông tin thiết bị">
          <div><span>Chế độ</span><strong>{current ? state?.mode : "—"}</strong></div>
          <div><span>Cập nhật từ ESP32</span>
            <strong>{state ? timeFormat.format(state.received_at * 1000) : "—"}</strong>
          </div>
          <div><span>Đồng bộ web</span><strong>{live ? "Thời gian thực" : "Định kỳ"}</strong></div>
        </section>

        <p className="notice" role="status">
          Đèn vàng{!current && state ? " (lần cuối)" : ""}: {!state ? "Chưa có trạng thái."
            : state.yellow_status === "on" ? "Sáng (AUTO)."
            : state.yellow_status === "off" ? "Tắt (MANUAL)."
            : "Cần nạp firmware mới để hiển thị đèn báo AUTO."}
        </p>

        <SensorDashboard sample={sample} live={live} online={online}
          settings={current && state?.settings_synced && settings?.version === state.settings_version ? settings : null}
          sensors={current ? state : null} />

        <h2 className="controls-heading" id="controls-heading">Điều khiển thiết bị</h2>
        <VoiceControl disabled={!available || !!pending} onExecuted={() => refresh.current()} />
        <Automation settings={settings} mode={current ? state?.mode : undefined}
          pending={pending} send={send} />
        {feedback && <p className={`feedback ${feedback.tone}`} role="status">{feedback.text}</p>}
        {guidance && <p className="notice" role="status">{guidance}</p>}
        <section className="controls" aria-labelledby="controls-heading">
          {controls.map(({ id, title, channel }) => {
            const on = state?.[id];
            const busy = pending === id;
            return (
              <article key={id} className={`device ${id} ${current && on ? "active" : ""}`}>
                <div className="device-top">
                  <span aria-hidden="true" className={`device-icon ${id}`}><i /><i /><i /></span>
                  <span className="channel">{channel}</span>
                </div>
                <h3>{title}</h3>
                <p className="reading">
                  <i aria-hidden="true" />
                  {current ? (on ? "Đang bật" : "Đang tắt")
                    : on === undefined ? "Chưa có trạng thái" : `Lần cuối: ${on ? "bật" : "tắt"}`}
                </p>
                <button
                  type="button"
                  aria-label={busy ? `Đang chờ ${title.toLowerCase()}`
                    : `${current && on ? "Tắt" : "Bật"} ${title.toLowerCase()}`}
                  disabled={!available || pending !== null}
                  onClick={() => void send(id, { actuator: id, requested_state: !on })}
                >
                  {busy ? "Đang chờ ESP32…" : current && on ? "Tắt" : "Bật"}
                </button>
              </article>
            );
          })}
        </section>

      </main>
    </div>
  );
}

createRoot(document.getElementById("root")!).render(<StrictMode><App /></StrictMode>);
