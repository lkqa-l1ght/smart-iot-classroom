"""Nhận dạng lệnh ngắn bằng Vosk trên server, dùng Gemini/Groq khi cần."""
import audioop
import base64
import http.client
import io
import json
import logging
import os
from pathlib import Path
import re
import ssl
import threading
import time
import unicodedata
import wave
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

import vosk

from .schemas import ActuatorRequest


logger = logging.getLogger(__name__)
COMMANDS = ("bật đèn", "tắt đèn", "bật quạt", "tắt quạt")
NEGATIONS = {"đừng", "không", "chưa", "khỏi", "cấm", "thôi"}
# Include non-commands so the decoder has alternatives to an actuator decision.
GRAMMAR = json.dumps([
    *COMMANDS, "mở đèn", "mở quạt", "đừng bật", "đừng tắt", "không bật",
    "không tắt", "đừng có", *sorted(NEGATIONS), "được", "và", "hay", "nữa",
    "à", "hả", "đi", "làm ơn", "hãy", "giúp", "cho", "tôi", "với", "cái",
    "xin chào", "cửa", "máy", "ti vi", "điện thoại", "bạn", "nhạc", "nước", "[unk]",
    "thắt dây", "bật đài", "tắt máy", "bật lửa", "tắt nhạc", "đóng cửa", "mở cửa", "bật ti vi",
], ensure_ascii=False)
MIN_WORD_CONFIDENCE = 0.95
GEMINI_MODELS = ("gemini-3.5-flash-lite", "gemini-3.1-flash-lite")
GEMINI_HOST = "generativelanguage.googleapis.com"
UNKNOWN = "không rõ"
# The ESP32 waits 30 s for the whole request.
ATTEMPT_TIMEOUT_S = 10
TOTAL_TIMEOUT_S = 20
RETRYABLE = {404, 429, 500, 502, 503, 504}
GROQ_TRANSCRIBE_URL = "https://api.groq.com/openai/v1/audio/transcriptions"
GROQ_MODEL = "whisper-large-v3-turbo"


def load_voice_model() -> vosk.Model | None:
    default = Path(__file__).resolve().parents[1] / "data" / "vosk-model-small-vn-0.4"
    path = Path(os.environ.get("VOICE_MODEL_DIR", default))
    if not path.is_dir():
        logger.warning("Local voice model unavailable, using cloud transcription")
        return None
    vosk.SetLogLevel(-1)
    return vosk.Model(str(path))


def recognize_short_command(wav_bytes: bytes, model: vosk.Model) -> tuple[str | None, bool]:
    """Return the local hypothesis and whether it can be used without verification."""
    try:
        with wave.open(io.BytesIO(wav_bytes), "rb") as source:
            if source.getnchannels() != 1 or source.getsampwidth() != 2:
                return None, False
            rate = source.getframerate()
            count = source.getnframes()
            if rate not in (8000, 16000) or count > 2 * rate:
                return None, False
            pcm = source.readframes(count)
    except (EOFError, wave.Error):
        return UNKNOWN, False
    if not pcm or len(pcm) != count * 2 or audioop.max(pcm, 2) < 160:
        return UNKNOWN, False
    if rate == 8000:
        pcm = audioop.ratecv(pcm, 2, 1, rate, 16000, None)[0]

    # Share only the immutable model. A recognizer owns one request's audio.
    recognizer = vosk.KaldiRecognizer(model, 16000, GRAMMAR)
    recognizer.SetWords(True)
    # Result() contains the completed segment when Vosk detects an endpoint.
    segments = []
    if recognizer.AcceptWaveform(pcm):
        segments.append(json.loads(recognizer.Result()))
    segments.append(json.loads(recognizer.FinalResult()))
    text = " ".join(segment["text"] for segment in segments if segment.get("text"))
    tokens = text.split()
    if NEGATIONS.intersection(tokens) or ("[unk]" in tokens and len(tokens) > 1):
        return UNKNOWN, False
    if sum(t in ("bật", "tắt", "mở") for t in tokens) > 1:
        return UNKNOWN, False
    if len(tokens) < 2:
        return None, False
    words = [word for segment in segments for word in segment.get("result", [])]
    confident = (text in COMMANDS and len(words) == 2
                 and all(word["conf"] >= MIN_WORD_CONFIDENCE for word in words))
    return text, confident


# ======================== 1. KẾT NỐI HTTPS KEEP-ALIVE TỚI GEMINI API ========================
_gemini_ssl = ssl.create_default_context()
_gemini_lock = threading.Lock()
_gemini_conn: http.client.HTTPSConnection | None = None


def _post_gemini(model: str, api_key: str, body: bytes, timeout: float) -> tuple[int, bytes]:
    """POST to Gemini API over a reused keep-alive HTTPS connection to skip repeat TLS handshakes."""
    global _gemini_conn
    path = f"/v1beta/models/{model}:generateContent"
    headers = {
        "x-goog-api-key": api_key,
        "Content-Type": "application/json",
        "User-Agent": "SmartClassroomIoT/1.0",
        "Connection": "keep-alive",
    }
    with _gemini_lock:
        for attempt in range(2):
            conn = _gemini_conn
            if conn is None:
                conn = http.client.HTTPSConnection(GEMINI_HOST, 443, timeout=timeout, context=_gemini_ssl)
                _gemini_conn = conn
            else:
                conn.timeout = timeout
            try:
                conn.request("POST", path, body=body, headers=headers)
                resp = conn.getresponse()
                data = resp.read()
                if resp.will_close:
                    conn.close()
                    _gemini_conn = None
                return resp.status, data
            except (http.client.HTTPException, OSError):
                try:
                    conn.close()
                except OSError:
                    pass
                _gemini_conn = None
                if attempt == 1:
                    raise
    raise RuntimeError("Gemini connection failed")


# ======================== 2. CHUẨN HÓA & PHÂN TÍCH 4 LỆNH TIẾNG VIỆT ========================
def normalize_text(text: str) -> str:
    cleaned = text.strip().lower().replace("đ", "d")
    decomposed = unicodedata.normalize("NFD", cleaned)
    ascii_only = "".join(ch for ch in decomposed if unicodedata.category(ch) != "Mn")
    return re.sub(r"[^a-z0-9\s]", " ", ascii_only)


_VERB = r"(?P<verb>bat|mo|turn on|tat|tac|cat|dong|ngat|turn off)"
_NOUN = r"(?P<noun>bong den|bong|den|light|lamp|led|quat|fan)"
_COMMAND_PATTERNS = (rf"{_VERB} (?:the )?{_NOUN}", rf"{_NOUN} (?P<verb>on|off)")
# Polite or filler words that may surround a command.
_FILLERS = {"hay", "ban", "oi", "giup", "gium", "ho", "cho", "toi", "minh", "em", "voi",
            "di", "nhe", "nha", "a", "len", "cai", "chiec", "trang", "please"}


def parse_voice_command(text: str) -> tuple[ActuatorRequest | None, str]:
    """Map voice text strictly to the 4 classroom actuator commands.

    The whole sentence must be one command, so "đừng bật đèn" or two commands
    at once are rejected instead of guessed.
    """
    norm = " ".join(normalize_text(text).split()).replace("lam on ", "")
    if not norm:
        return None, "Không nghe rõ câu lệnh."

    core = " ".join(word for word in norm.split() if word not in _FILLERS)
    for pattern in _COMMAND_PATTERNS:
        match = re.fullmatch(pattern, core)
        if not match:
            continue
        on = match["verb"] in ("bat", "mo", "turn on", "on")
        fan = match["noun"] in ("quat", "fan")
        summary = f"{'Bật' if on else 'Tắt'} {'quạt' if fan else 'đèn trắng'}"
        return ActuatorRequest(actuator="fan" if fan else "led", requested_state=on), summary

    return None, f"Chưa hiểu lệnh: \"{text.strip()}\". Chỉ hỗ trợ: bật đèn, tắt đèn, bật quạt, tắt quạt."


# ======================== 3. GỌI AI NHẬN DẠNG GIỌNG NÓI (GEMINI / GROQ) ========================
def transcribe_with_gemini(wav_bytes: bytes, api_key: str) -> str:
    """Preserve negations and extra words for the full-sentence command parser."""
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
                            "Chép nguyên văn toàn bộ câu tiếng Việt nghe được, kể cả từ đầu, "
                            "từ phủ định như đừng, không, chưa, và mọi từ sau câu lệnh. "
                            "Chỉ trả bản chép, không diễn giải hay thực hiện lệnh. "
                            "Nếu im lặng, nhiễu, thiếu từ hoặc không chắc chắn, trả không rõ."
                        )
                    },
                ]
            }
        ],
        "generationConfig": {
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
        if remaining < 2:
            break
        try:
            status, raw = _post_gemini(model, api_key, body, timeout=min(ATTEMPT_TIMEOUT_S, remaining))
            if status >= 400:
                detail = raw.decode("utf-8", errors="ignore")[:200]
                last_error = RuntimeError(f"Lỗi Gemini STT ({model}, {status}): {detail}")
                if status not in RETRYABLE:
                    break
                continue
            data = json.loads(raw.decode("utf-8"))
            candidates = data.get("candidates") or [{}]
            if candidates[0].get("finishReason") != "STOP":
                return UNKNOWN
            parts = candidates[0].get("content", {}).get("parts", [])
            answer = "".join(str(p.get("text", "")) for p in parts if not p.get("thought")).strip()
            return answer.strip('"') or UNKNOWN
        except (http.client.HTTPException, OSError, ValueError) as exc:
            last_error = RuntimeError(f"Không kết nối được Gemini STT ({model}): {exc}")
    raise last_error


def transcribe_wav(wav_bytes: bytes, gemini_api_key: str = "", groq_api_key: str = "",
                   model: vosk.Model | None = None) -> str:
    expected = None
    if model is not None:
        local, confident = recognize_short_command(wav_bytes, model)
        if local == UNKNOWN:
            logger.info("Voice: local rejection")
            return UNKNOWN
        if confident:
            logger.info("Voice: local command accepted")
            return local
        if not gemini_api_key and not groq_api_key:
            return UNKNOWN
        if local:
            # A breathy "thắt" is ambiguous. Only a matching transcription
            # of the OFF command can confirm it, never execute it directly.
            hypothesis = local.replace("thắt ", "tắt ", 1)
            expected, _ = parse_voice_command(hypothesis)
            if expected is None:
                return UNKNOWN
        logger.info("Voice: using cloud transcription (%s)",
                    "verify local hypothesis" if expected is not None else "no complete local hypothesis")
    if gemini_api_key:
        transcript = transcribe_with_gemini(wav_bytes, gemini_api_key)
    elif groq_api_key:
        transcript = transcribe_with_groq(wav_bytes, groq_api_key)
    else:
        raise RuntimeError("Chưa cấu hình GEMINI_API_KEY (hoặc GROQ_API_KEY) trên server.")
    if expected is not None and parse_voice_command(transcript)[0] != expected:
        logger.info("Voice: cloud did not confirm local hypothesis")
        return UNKNOWN
    return transcript


def transcribe_with_groq(wav_bytes: bytes, groq_api_key: str) -> str:
    boundary = "----ClassroomVoiceBoundary9f3a"
    parts = [
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="model"\r\n\r\n'
        f"{GROQ_MODEL}\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="language"\r\n\r\n'
        f"vi\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="prompt"\r\n\r\n'
        f"bật đèn, tắt đèn, bật quạt, tắt quạt\r\n".encode("utf-8"),
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="file"; filename="command.wav"\r\n'
        f"Content-Type: audio/wav\r\n\r\n".encode("utf-8"),
        wav_bytes,
        f"\r\n--{boundary}--\r\n".encode("utf-8"),
    ]
    req = Request(
        GROQ_TRANSCRIBE_URL,
        data=b"".join(parts),
        method="POST",
        headers={
            "Authorization": f"Bearer {groq_api_key}",
            "Content-Type": f"multipart/form-data; boundary={boundary}",
            "User-Agent": "SmartClassroomIoT/1.0",
        },
    )
    try:
        with urlopen(req, timeout=20) as response:
            data = json.loads(response.read().decode("utf-8"))
            return str(data.get("text", "")).strip()
    except HTTPError as exc:
        detail = exc.read().decode("utf-8", errors="ignore")[:200]
        raise RuntimeError(f"Lỗi Groq STT ({exc.code}): {detail}") from exc
    except (URLError, OSError, ValueError) as exc:
        raise RuntimeError(f"Không kết nối được Groq STT: {exc}") from exc
