"""Nhận dạng lệnh giọng nói 2 tầng tối ưu độ trễ và độ ổn định:
- Hỗ trợ cả WAV PCM 16-bit (8/16 kHz) và WAV G.711 mu-law 8-bit (8/16 kHz).
- Tầng 1: Vosk cục bộ trên server (fast-path ~25 ms khi đủ tin cậy, từ chối nhanh khi phủ định rõ).
- Tầng 2: Fallback Cloud STT (Groq Whisper keep-alive / Gemini Flash-Lite keep-alive) khi mơ hồ,
  có tự động dự phòng chéo giữa các provider và không để Vosk phủ quyết nhầm kết quả từ Cloud.
"""
import audioop
import base64
from dataclasses import dataclass
import http.client
import json
import logging
import os
from pathlib import Path
import re
import ssl
import struct
import threading
import time
import unicodedata

import vosk

from .schemas import ActuatorRequest


logger = logging.getLogger(__name__)
NEGATIONS = {"đừng", "không", "chưa", "khỏi", "cấm", "thôi"}
# ASCII-normalized negation tokens blocked unconditionally in parse_voice_command.
_NORM_NEGATIONS = {"dung", "khong", "chua", "khoi", "cam", "thoi", "ko"}

# Grammar gọn và sạch cho Vosk small-vn-0.4:
# - Bao gồm đủ 4 lệnh + biến thể tự nhiên ("mở đèn", "bật đèn đi", ...).
# - Giữ các cụm phủ định và cụm ngoài lề thực tế để chống kích hoạt nhầm.
# - Loại bỏ các âm tiết dễ bắt nhầm tiếng rè/quạt (vd: "xin", "vi" tách lẻ, "thắt", "đài").
GRAMMAR = json.dumps([
    "bật đèn", "tắt đèn", "bật quạt", "tắt quạt",
    "mở đèn", "mở quạt",
    "bật đèn lên", "bật đèn đi", "tắt đèn đi",
    "bật quạt lên", "bật quạt đi", "tắt quạt đi",
    "đừng bật đèn", "đừng tắt đèn", "đừng bật quạt", "đừng tắt quạt",
    "không bật đèn", "không tắt đèn", "không bật quạt", "không tắt quạt",
    "chưa bật", "chưa tắt", "thôi đừng", "khỏi bật", "khỏi tắt", "cấm bật", "cấm tắt",
    "làm ơn", "hãy", "giúp", "cho tôi", "với", "nhé", "nha",
    "cảm ơn", "mở cửa", "đóng cửa", "tắt máy", "bật nhạc", "tắt nhạc",
    "điện thoại", "nước", "bạn", "cái", "[unk]",
], ensure_ascii=False)

# Ngưỡng tin cậy cho tầng 1 (Vosk).
CLOUD_MIN_WORD_CONF = 0.85
CLOUD_AVG_WORD_CONF = 0.90
OFFLINE_MIN_WORD_CONF = 0.72
OFFLINE_AVG_WORD_CONF = 0.80
NEGATION_REJECT_CONF = 0.85
OTHER_REJECT_CONF = 0.92

# Padding im lặng 16 kHz (150 ms đầu + 250 ms cuối) giúp Kaldi MFCC/TDNN ổn định biên âm tiết.
_VOSK_LEAD_SILENCE = b"\x00" * (16000 * 2 * 150 // 1000)
_VOSK_TAIL_SILENCE = b"\x00" * (16000 * 2 * 250 // 1000)
_MAX_AUDIO_SECONDS = 3.5
_MIN_AUDIO_SECONDS = 0.12

GEMINI_MODELS = ("gemini-3.5-flash-lite", "gemini-3.1-flash-lite", "gemini-2.5-flash-lite")
GEMINI_HOST = "generativelanguage.googleapis.com"
GROQ_HOST = "api.groq.com"
GROQ_PATH = "/openai/v1/audio/transcriptions"
GROQ_MODEL = "whisper-large-v3-turbo"
UNKNOWN = "không rõ"

# ESP32 chờ tối đa 30 s cho toàn bộ HTTP POST.
ATTEMPT_TIMEOUT_S = 8.0
TOTAL_TIMEOUT_S = 18.0
RETRYABLE = {404, 408, 429, 500, 502, 503, 504}


@dataclass(frozen=True)
class DecodedAudio:
    pcm16k: bytes
    audio_format: int
    original_rate: int
    duration_ms: int


@dataclass(frozen=True)
class LocalResult:
    decision: str  # "accept" | "reject" | "ambiguous"
    text: str
    words: list[tuple[str, float]]
    elapsed_ms: float


# ======================== 1. NẠP MODEL & GIẢI MÃ WAV ĐA ĐỊNH DẠNG ========================
def load_voice_model() -> vosk.Model | None:
    default = Path(__file__).resolve().parents[1] / "data" / "vosk-model-small-vn-0.4"
    path = Path(os.environ.get("VOICE_MODEL_DIR", default))
    if not path.is_dir():
        logger.warning("Local voice model unavailable, using cloud transcription")
        return None
    vosk.SetLogLevel(-1)
    return vosk.Model(str(path))


def _normalize_pcm16(pcm: bytes) -> bytes:
    """Chuẩn hóa âm lượng theo phân vị ~99.5% khi tín hiệu còn nhỏ, tránh bị ảnh hưởng bởi 1 xung nhọn."""
    sample_count = len(pcm) // 2
    if sample_count == 0:
        return pcm
    peak = audioop.max(pcm, 2)
    if peak <= 0 or peak >= 18000:
        return pcm

    # Lấy mẫu thưa bước 4 để tính phân vị 99.5% rất nhanh (<0.5 ms cho 2.5s @ 16kHz).
    step = max(1, sample_count // 8000)
    samples = struct.unpack_from(f"<{sample_count}h", pcm)
    mags = sorted(abs(samples[i]) for i in range(0, sample_count, step))
    p995 = mags[max(0, len(mags) - max(1, len(mags) // 200) - 1)]
    ref = max(p995, peak // 3)
    if ref <= 0 or ref >= 18000:
        return pcm
    gain = min(16.0, 22000.0 / ref)
    if gain <= 1.1:
        return pcm
    return audioop.mul(pcm, 2, gain)


def decode_wav_to_pcm16k(wav_bytes: bytes) -> DecodedAudio | None:
    """Giải mã WAV mono (PCM 16-bit format=1 hoặc G.711 mu-law 8-bit format=7) sang PCM 16 kHz 16-bit."""
    if len(wav_bytes) < 44 or wav_bytes[:4] != b"RIFF" or wav_bytes[8:12] != b"WAVE":
        return None

    offset = 12
    audio_format = 0
    channels = 0
    rate = 0
    bits = 0
    raw_data: bytes | None = None
    total_len = len(wav_bytes)

    while offset + 8 <= total_len:
        chunk_id = wav_bytes[offset:offset + 4]
        chunk_size = struct.unpack_from("<I", wav_bytes, offset + 4)[0]
        data_start = offset + 8
        data_end = min(total_len, data_start + chunk_size)
        if chunk_id == b"fmt " and data_end - data_start >= 16:
            audio_format, channels, rate, _byte_rate, _block_align, bits = struct.unpack_from(
                "<HHIIHH", wav_bytes, data_start
            )
        elif chunk_id == b"data":
            raw_data = wav_bytes[data_start:data_end]
            break
        offset = data_start + chunk_size + (chunk_size & 1)

    if raw_data is None or channels != 1 or rate not in (8000, 16000):
        return None

    if audio_format == 1 and bits == 16:
        sample_count = len(raw_data) // 2
        if sample_count == 0:
            return None
        pcm = raw_data[:sample_count * 2]
    elif audio_format == 7 and bits == 8:
        sample_count = len(raw_data)
        if sample_count == 0:
            return None
        pcm = audioop.ulaw2lin(raw_data, 2)
    else:
        return None

    duration_s = sample_count / rate
    if duration_s < _MIN_AUDIO_SECONDS or duration_s > _MAX_AUDIO_SECONDS:
        return None
    if audioop.max(pcm, 2) < 80:
        return None

    if rate == 8000:
        pcm = audioop.ratecv(pcm, 2, 1, 8000, 16000, None)[0]
    pcm = _normalize_pcm16(pcm)
    return DecodedAudio(
        pcm16k=pcm,
        audio_format=audio_format,
        original_rate=rate,
        duration_ms=int(round(duration_s * 1000)),
    )


def encode_pcm16k_wav(pcm16k: bytes) -> bytes:
    """Đóng gói PCM 16 kHz 16-bit mono thành file WAV chuẩn để gửi cho Gemini / Groq."""
    data_size = len(pcm16k)
    header = struct.pack(
        "<4sI4s4sIHHIIHH4sI",
        b"RIFF", 36 + data_size, b"WAVE",
        b"fmt ", 16, 1, 1, 16000, 32000, 2, 16,
        b"data", data_size,
    )
    return header + pcm16k


# ======================== 2. TẦNG 1: NHẬN DẠNG NHANH CỤC BỘ BẰNG VOSK ========================
def recognize_local(pcm16k: bytes, model: vosk.Model, *, has_cloud: bool) -> LocalResult:
    started = time.perf_counter()
    padded = _VOSK_LEAD_SILENCE + pcm16k + _VOSK_TAIL_SILENCE
    recognizer = vosk.KaldiRecognizer(model, 16000, GRAMMAR)
    recognizer.SetWords(True)
    segments = []
    if recognizer.AcceptWaveform(padded):
        segments.append(json.loads(recognizer.Result()))
    segments.append(json.loads(recognizer.FinalResult()))
    elapsed_ms = (time.perf_counter() - started) * 1000.0

    text = " ".join(seg["text"] for seg in segments if seg.get("text"))
    raw_words = [word for seg in segments for word in seg.get("result", [])]
    word_pairs = [(w["word"], round(float(w.get("conf", 0.0)), 3)) for w in raw_words]
    tokens = text.split()

    if not tokens or not word_pairs:
        return LocalResult("ambiguous", text, word_pairs, elapsed_ms)

    # 1) Phủ định rõ ràng (độ tin cậy cao) -> từ chối nhanh để bảo vệ an toàn.
    neg_confs = [conf for word, conf in word_pairs if word in NEGATIONS]
    if neg_confs and max(neg_confs) >= NEGATION_REJECT_CONF:
        return LocalResult("reject", text, word_pairs, elapsed_ms)

    # 2) Lệnh hợp lệ sạch (không chứa [unk] và không chứa phủ định) -> chấp nhận nhanh (~25 ms).
    if "[unk]" not in tokens and not NEGATIONS.intersection(tokens):
        command, _ = parse_voice_command(text)
        min_conf = min(conf for _, conf in word_pairs)
        avg_conf = sum(conf for _, conf in word_pairs) / len(word_pairs)
        if command is not None:
            min_req = CLOUD_MIN_WORD_CONF if has_cloud else OFFLINE_MIN_WORD_CONF
            avg_req = CLOUD_AVG_WORD_CONF if has_cloud else OFFLINE_AVG_WORD_CONF
            if min_conf >= min_req and avg_conf >= avg_req:
                return LocalResult("accept", text, word_pairs, elapsed_ms)
        elif len(word_pairs) >= 2 and min_conf >= OTHER_REJECT_CONF:
            # Câu ngoài lề rất rõ ràng (vd: "mở cửa", "đóng cửa", "cảm ơn") -> từ chối nhanh.
            return LocalResult("reject", text, word_pairs, elapsed_ms)

    # 3) Mọi trường hợp mơ hồ (nhiễu quạt, có [unk], độ tin cậy thấp) -> chuyển Cloud STT quyết định.
    return LocalResult("ambiguous", text, word_pairs, elapsed_ms)


# ======================== 3. KẾT NỐI HTTPS KEEP-ALIVE (GEMINI & GROQ) ========================
_tls_context = ssl.create_default_context()


class _KeepAliveClient:
    """Duy trì 1 kết nối HTTPS keep-alive theo host để bỏ qua bước bắt tay TLS lặp lại."""

    def __init__(self, host: str):
        self.host = host
        self._lock = threading.Lock()
        self._conn: http.client.HTTPSConnection | None = None

    def post(self, path: str, body: bytes, headers: dict[str, str], timeout: float) -> tuple[int, bytes]:
        req_headers = {
            "User-Agent": "SmartClassroomIoT/1.0",
            "Connection": "keep-alive",
            **headers,
        }
        with self._lock:
            for attempt in range(2):
                conn = self._conn
                if conn is None:
                    conn = http.client.HTTPSConnection(self.host, 443, timeout=timeout, context=_tls_context)
                    self._conn = conn
                else:
                    conn.timeout = timeout
                try:
                    conn.request("POST", path, body=body, headers=req_headers)
                    resp = conn.getresponse()
                    data = resp.read()
                    if resp.will_close:
                        conn.close()
                        self._conn = None
                    return resp.status, data
                except (http.client.HTTPException, OSError):
                    try:
                        conn.close()
                    except OSError:
                        pass
                    self._conn = None
                    if attempt == 1:
                        raise
        raise RuntimeError(f"HTTPS connection failed ({self.host})")


_gemini_http = _KeepAliveClient(GEMINI_HOST)
_groq_http = _KeepAliveClient(GROQ_HOST)


# ======================== 4. CHUẨN HÓA & PHÂN TÍCH 4 LỆNH TIẾNG VIỆT ========================
def normalize_text(text: str) -> str:
    cleaned = text.strip().lower().replace("đ", "d")
    decomposed = unicodedata.normalize("NFD", cleaned)
    ascii_only = "".join(ch for ch in decomposed if unicodedata.category(ch) != "Mn")
    return re.sub(r"[^a-z0-9\s]", " ", ascii_only)


_VERB = r"(?P<verb>bat|mo|turn on|tat|tac|cat|dong|ngat|turn off)"
_NOUN = r"(?P<noun>bong den|bong|den|light|lamp|led|quat|fan)"
_COMMAND_PATTERNS = (rf"{_VERB} (?:the )?{_NOUN}", rf"{_NOUN} (?P<verb>on|off)")
# Từ đệm lịch sự có thể xuất hiện quanh câu lệnh; tuyệt đối không chứa từ phủ định.
_FILLERS = {
    "hay", "ban", "oi", "giup", "gium", "ho", "cho", "toi", "minh", "em",
    "voi", "di", "nhe", "nha", "nao", "a", "len", "xuong", "cai", "chiec",
    "trang", "please",
}


def parse_voice_command(text: str) -> tuple[ActuatorRequest | None, str]:
    """Ánh xạ nghiêm ngặt toàn bộ câu nói về 4 lệnh điều khiển đèn/quạt.

    Toàn câu phải là một lệnh duy nhất; mọi câu có từ phủ định ("đừng bật đèn",
    "không tắt quạt") hoặc hai lệnh cùng lúc đều bị từ chối.
    """
    norm = " ".join(normalize_text(text).split()).replace("lam on ", "")
    if not norm or norm == "khong ro":
        return None, "Không nghe rõ câu lệnh."

    words = norm.split()
    if _NORM_NEGATIONS.intersection(words):
        return None, f"Bỏ qua câu phủ định: \"{text.strip()}\"."

    core = " ".join(word for word in words if word not in _FILLERS)
    for pattern in _COMMAND_PATTERNS:
        match = re.fullmatch(pattern, core)
        if not match:
            continue
        on = match["verb"] in ("bat", "mo", "turn on", "on")
        fan = match["noun"] in ("quat", "fan")
        summary = f"{'Bật' if on else 'Tắt'} {'quạt' if fan else 'đèn trắng'}"
        return ActuatorRequest(actuator="fan" if fan else "led", requested_state=on), summary

    return None, f"Chưa hiểu lệnh: \"{text.strip()}\". Chỉ hỗ trợ: bật đèn, tắt đèn, bật quạt, tắt quạt."


# ======================== 5. TẦNG 2: GỌI CLOUD STT (GROQ WHISPER & GEMINI) ========================
def transcribe_with_gemini(wav_bytes: bytes, api_key: str) -> str:
    """Chép nguyên văn tiếng Việt bằng Gemini (giữ nguyên từ phủ định để parser kiểm tra)."""
    payload = {
        "contents": [
            {
                "parts": [
                    {
                        "inline_data": {
                            "mime_type": "audio/wav",
                            "data": base64.b64encode(wav_bytes).decode("ascii"),
                        }
                    },
                    {
                        "text": (
                            "Chép nguyên văn toàn bộ câu tiếng Việt ngắn nghe được, giữ nguyên từ phủ định "
                            "(đừng, không, chưa, khỏi, thôi) và mọi từ phụ. Chỉ trả đúng văn bản nghe được. "
                            "Nếu im lặng hoặc không nghe rõ, trả: không rõ"
                        )
                    },
                ]
            }
        ],
        "generationConfig": {
            "temperature": 0.0,
            "thinkingConfig": {
                "thinkingLevel": "MINIMAL",
                "includeThoughts": False,
            },
            "responseMimeType": "text/plain",
        },
    }
    body = json.dumps(payload).encode("utf-8")
    deadline = time.monotonic() + TOTAL_TIMEOUT_S
    last_error = RuntimeError("Không có model Gemini khả dụng.")
    for model in GEMINI_MODELS:
        remaining = deadline - time.monotonic()
        if remaining < 2.0:
            break
        try:
            status, raw = _gemini_http.post(
                f"/v1beta/models/{model}:generateContent",
                body=body,
                headers={"x-goog-api-key": api_key, "Content-Type": "application/json"},
                timeout=min(ATTEMPT_TIMEOUT_S, remaining),
            )
            if status >= 400:
                detail = raw.decode("utf-8", errors="ignore")[:200]
                last_error = RuntimeError(f"Lỗi Gemini STT ({model}, {status}): {detail}")
                if status not in RETRYABLE:
                    break
                continue
            data = json.loads(raw.decode("utf-8"))
            candidates = data.get("candidates") or [{}]
            parts = candidates[0].get("content", {}).get("parts", [])
            answer = "".join(str(p.get("text", "")) for p in parts if not p.get("thought")).strip()
            answer = answer.splitlines()[0].strip(' "\'.') if answer else ""
            return answer or UNKNOWN
        except (http.client.HTTPException, OSError, ValueError) as exc:
            last_error = RuntimeError(f"Không kết nối được Gemini STT ({model}): {exc}")
    raise last_error


def transcribe_with_groq(wav_bytes: bytes, groq_api_key: str) -> str:
    """Chép nguyên văn tiếng Việt bằng Groq Whisper-large-v3-turbo qua kết nối keep-alive."""
    boundary = "----ClassroomVoiceBoundary9f3a"
    parts = [
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="model"\r\n\r\n'
        f"{GROQ_MODEL}\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="language"\r\n\r\n'
        f"vi\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="temperature"\r\n\r\n'
        f"0\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="prompt"\r\n\r\n'
        f"bật đèn, tắt đèn, bật quạt, tắt quạt, đừng bật đèn, không tắt quạt\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="file"; filename="command.wav"\r\n'
        f"Content-Type: audio/wav\r\n\r\n".encode("utf-8"),
        wav_bytes,
        f"\r\n--{boundary}--\r\n".encode("utf-8"),
    ]
    body = b"".join(parts)
    try:
        status, raw = _groq_http.post(
            GROQ_PATH,
            body=body,
            headers={
                "Authorization": f"Bearer {groq_api_key}",
                "Content-Type": f"multipart/form-data; boundary={boundary}",
            },
            timeout=ATTEMPT_TIMEOUT_S,
        )
        if status >= 400:
            detail = raw.decode("utf-8", errors="ignore")[:200]
            raise RuntimeError(f"Lỗi Groq STT ({status}): {detail}")
        data = json.loads(raw.decode("utf-8"))
        return str(data.get("text", "")).strip() or UNKNOWN
    except (http.client.HTTPException, OSError, ValueError) as exc:
        raise RuntimeError(f"Không kết nối được Groq STT: {exc}") from exc


# ======================== 6. ĐIỀU PHỐI 2 TẦNG (VOSK -> GROQ / GEMINI) ========================
def transcribe_wav(
    wav_bytes: bytes,
    gemini_api_key: str = "",
    groq_api_key: str = "",
    model: vosk.Model | None = None,
) -> str:
    decoded = decode_wav_to_pcm16k(wav_bytes)
    if decoded is None:
        logger.info("Voice: invalid or silent audio (%d bytes)", len(wav_bytes))
        return UNKNOWN

    fmt_name = "ulaw" if decoded.audio_format == 7 else "pcm16"
    has_cloud = bool(gemini_api_key or groq_api_key)
    local_info = "vosk=disabled"

    if model is not None:
        local = recognize_local(decoded.pcm16k, model, has_cloud=has_cloud)
        local_info = f"vosk={local.text!r}({local.words}, {local.elapsed_ms:.0f}ms)"
        if local.decision == "accept":
            logger.info(
                "Voice: fmt=%s/%dHz dur=%dms %s -> local_accept",
                fmt_name, decoded.original_rate, decoded.duration_ms, local_info,
            )
            return local.text
        if local.decision == "reject":
            logger.info(
                "Voice: fmt=%s/%dHz dur=%dms %s -> local_reject",
                fmt_name, decoded.original_rate, decoded.duration_ms, local_info,
            )
            return UNKNOWN
        if not has_cloud:
            logger.info(
                "Voice: fmt=%s/%dHz dur=%dms %s -> local_ambiguous (no cloud keys)",
                fmt_name, decoded.original_rate, decoded.duration_ms, local_info,
            )
            return UNKNOWN

    # Fallback sang Cloud STT bằng WAV PCM 16 kHz đã chuẩn hóa âm lượng.
    # Ưu tiên Groq Whisper (chuyên ASR, ~250-450 ms), lỗi tự động chuyển sang Gemini.
    cloud_wav = encode_pcm16k_wav(decoded.pcm16k)
    providers = []
    if groq_api_key:
        providers.append(("groq", transcribe_with_groq, groq_api_key))
    if gemini_api_key:
        providers.append(("gemini", transcribe_with_gemini, gemini_api_key))

    if not providers:
        raise RuntimeError("Chưa cấu hình GEMINI_API_KEY (hoặc GROQ_API_KEY) trên server.")

    last_error: RuntimeError | None = None
    for name, fn, key in providers:
        t0 = time.perf_counter()
        try:
            transcript = fn(cloud_wav, key)
            cloud_ms = (time.perf_counter() - t0) * 1000.0
            logger.info(
                "Voice: fmt=%s/%dHz dur=%dms %s -> cloud_%s=%r (%.0fms)",
                fmt_name, decoded.original_rate, decoded.duration_ms, local_info, name, transcript, cloud_ms,
            )
            return transcript
        except RuntimeError as exc:
            last_error = exc
            logger.warning("Voice: cloud_%s failed (%s), trying next provider", name, exc)

    assert last_error is not None
    raise last_error
