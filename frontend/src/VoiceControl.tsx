// ============================================================================
// ĐIỀU KHIỂN GIỌNG NÓI TRÊN TRÌNH DUYỆT (WEB SPEECH API - TIẾNG VIỆT vi-VN)
// - Thu âm giọng nói từ micro điện thoại/laptop, gửi câu lệnh tới POST /api/voice/command.
// - Hỗ trợ 4 lệnh: bật đèn, tắt đèn, bật quạt, tắt quạt.
// ============================================================================
import { useEffect, useRef, useState } from "react";

type SpeechRecognitionLike = {
  lang: string;
  interimResults: boolean;
  maxAlternatives: number;
  onresult: ((event: { results: ArrayLike<ArrayLike<{ transcript: string }>> }) => void) | null;
  onerror: ((event: { error: string }) => void) | null;
  onend: (() => void) | null;
  start: () => void;
  stop: () => void;
};

type Props = {
  disabled: boolean;
  onExecuted: () => Promise<void>;
};

function getSpeechCtor(): (new () => SpeechRecognitionLike) | null {
  const win = window as unknown as {
    SpeechRecognition?: new () => SpeechRecognitionLike;
    webkitSpeechRecognition?: new () => SpeechRecognitionLike;
  };
  return win.SpeechRecognition ?? win.webkitSpeechRecognition ?? null;
}

export function VoiceControl({ disabled, onExecuted }: Props) {
  const [listening, setListening] = useState(false);
  const [sending, setSending] = useState(false);
  const [status, setStatus] = useState<{ tone: "info" | "success" | "error"; text: string } | null>(null);
  const recognitionRef = useRef<SpeechRecognitionLike | null>(null);
  const supported = typeof window !== "undefined" && getSpeechCtor() !== null;

  useEffect(() => () => recognitionRef.current?.stop(), []);

  // Gửi câu văn bản nhận dạng được lên Backend để điều khiển ESP32.
  async function submitTranscript(text: string) {
    setSending(true);
    setStatus({ tone: "info", text: `Đã nghe: "${text}" — đang gửi lệnh tới ESP32…` });
    try {
      const response = await fetch("/api/voice/command", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ text }),
        signal: AbortSignal.timeout(30000),
      });
      // Proxy and login errors are plain text or HTML, not JSON.
      const result = await response.json().catch(() => null);
      if (!response.ok || !result) {
        throw new Error(result?.detail?.message ?? (typeof result?.detail === "string" ? result.detail : null) ?? "Không thực hiện được lệnh giọng nói.");
      }
      setStatus({
        tone: "success",
        text: `Đã thực hiện: ${result.action} ("${result.transcript}").`,
      });
    } catch (error) {
      setStatus({
        tone: "error",
        text: error instanceof Error ? error.message : "Lỗi gửi lệnh giọng nói.",
      });
    } finally {
      setSending(false);
      await onExecuted().catch(() => undefined);
    }
  }

  // Bật / dừng nhận dạng giọng nói bằng Web Speech API (lang = vi-VN).
  function toggleListening() {
    if (listening) {
      recognitionRef.current?.stop();
      setListening(false);
      return;
    }
    const Ctor = getSpeechCtor();
    if (!Ctor) {
      setStatus({ tone: "error", text: "Trình duyệt chưa hỗ trợ nhận dạng giọng nói (hãy dùng Chrome hoặc Edge)." });
      return;
    }
    const recognition = new Ctor();
    recognition.lang = "vi-VN";
    recognition.interimResults = false;
    recognition.maxAlternatives = 1;
    recognitionRef.current = recognition;
    setListening(true);
    setStatus({ tone: "info", text: "Đang nghe… Hãy nói: bật đèn, tắt đèn, bật quạt hoặc tắt quạt." });

    recognition.onresult = (event) => {
      const transcript = event.results[0]?.[0]?.transcript?.trim() ?? "";
      setListening(false);
      if (transcript) {
        void submitTranscript(transcript);
      } else {
        setStatus({ tone: "error", text: "Không nghe rõ giọng nói. Hãy thử lại." });
      }
    };
    recognition.onerror = (event) => {
      setListening(false);
      const msg = event.error === "not-allowed"
        ? "Trình duyệt bị chặn quyền micro. Hãy cấp quyền micro cho trang web."
        : event.error === "no-speech"
          ? "Không phát hiện giọng nói. Hãy thử bấm lại và nói rõ hơn."
          : `Lỗi nhận dạng giọng nói (${event.error}).`;
      setStatus({ tone: "error", text: msg });
    };
    recognition.onend = () => {
      setListening(false);
      // Ended without a result or an error: replace the stale "listening" message.
      setStatus((current) => current?.text.startsWith("Đang nghe")
        ? { tone: "error", text: "Không nghe được lệnh. Hãy thử lại." }
        : current);
    };
    try {
      recognition.start();
    } catch {
      setListening(false);
      setStatus({ tone: "error", text: "Không khởi động được micro. Hãy thử lại." });
    }
  }

  return (
    <section className="voice-panel" aria-label="Điều khiển bằng giọng nói">
      <div className="voice-row">
        <div>
          <strong>Điều khiển giọng nói</strong>
          <p className="voice-hint">Hỗ trợ 4 lệnh: “bật đèn”, “tắt đèn”, “bật quạt”, “tắt quạt”.</p>
        </div>
        <button
          type="button"
          className={`voice-btn ${listening ? "listening" : ""}`}
          disabled={disabled || sending || !supported}
          onClick={toggleListening}
        >
          {sending ? "Đang gửi…" : listening ? "⏹ Dừng nghe" : "🎙️ Nói lệnh"}
        </button>
      </div>
      {!supported && (
        <p className="voice-status error" role="status">
          Trình duyệt này chưa hỗ trợ Web Speech API. Hãy mở bằng Chrome, Edge hoặc Safari mới nhất.
        </p>
      )}
      {status && (
        <p className={`voice-status ${status.tone}`} role="status">
          {status.text}
        </p>
      )}
    </section>
  );
}
