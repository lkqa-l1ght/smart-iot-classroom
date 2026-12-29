"""Điểm khởi chạy trên Render (HTTPS): bảo vệ dashboard bằng Basic Auth,
xác thực WebSocket bằng cookie và xác thực ESP32 upload giọng nói bằng X-Voice-Token.
Chỉ endpoint /healthz được mở công khai cho health check của Render.
"""
import base64
import logging
import os
import secrets
from pathlib import Path

import uvicorn
from starlette.datastructures import Headers, MutableHeaders
from starlette.requests import HTTPConnection
from starlette.responses import PlainTextResponse
from starlette.staticfiles import StaticFiles

from app.config import Settings
from app.main import create_app


# ======================== 1. MIDDLEWARE BẢO MẬT WEB, WEBSOCKET & VOICE ========================
class ProtectedDashboard:
    def __init__(self, app, password, origin, voice_token=""):
        if len(password) < 16 or not password.isascii():
            raise ValueError("Set WEB_PASSWORD to at least 16 ASCII characters")
        self.app = app
        self.origin = origin
        self.auth = b"Basic " + base64.b64encode(("admin:" + password).encode())
        self.voice_token = voice_token.encode() if voice_token else b""
        self.ws_token = secrets.token_urlsafe(32)

    async def __call__(self, scope, receive, send):
        if scope["type"] == "lifespan":
            return await self.app(scope, receive, send)
        headers = Headers(scope=scope)
        if scope["type"] == "websocket":
            token = HTTPConnection(scope).cookies.get("__Host-classroom", "")
            if headers.get("origin") != self.origin or not secrets.compare_digest(
                token.encode(), self.ws_token.encode()
            ):
                await send({"type": "websocket.close", "code": 1008})
                return
            return await self.app(scope, receive, send)
        if scope["path"] == "/healthz":
            return await PlainTextResponse("ok")(scope, receive, send)
        if scope["path"] == "/api/voice/audio" and scope["method"] == "POST":
            token = headers.get("x-voice-token", "").encode()
            if self.voice_token and secrets.compare_digest(token, self.voice_token):
                return await self.app(scope, receive, send)
            logging.getLogger(__name__).warning("Voice upload rejected: bad or missing token")
            return await PlainTextResponse("Unauthorized", 401)(scope, receive, send)
        if not secrets.compare_digest(headers.get("authorization", "").encode(), self.auth):
            return await PlainTextResponse("Login required", 401, headers={
                "WWW-Authenticate": 'Basic realm="Classroom"', "Cache-Control": "no-store"
            })(scope, receive, send)
        if scope["method"] not in ("GET", "HEAD") and headers.get("origin") != self.origin:
            return await PlainTextResponse("Forbidden", 403)(scope, receive, send)

        async def secure_send(message):
            if message["type"] == "http.response.start":
                response = MutableHeaders(scope=message)
                response["Cache-Control"] = "private, no-store"
                response["X-Frame-Options"] = "DENY"
                if scope["path"] in ("/", "/index.html", "/api/devices/state"):
                    response.append("set-cookie", "__Host-classroom=" + self.ws_token +
                                    "; Path=/; HttpOnly; Secure; SameSite=Strict")
            await send(message)
        await self.app(scope, receive, secure_send)


# ======================== 2. KHỞI TẠO ỨNG DỤNG FASTAPI + GIAO DIỆN TĨNH ========================
def build():
    origin = "https://" + os.environ["RENDER_EXTERNAL_HOSTNAME"]
    cfg = Settings(_env_file=None, mqtt_tls=True, mqtt_port=8883,
                   cors_origins=origin, mqtt_host=os.environ["MQTT_HOST"],
                   mqtt_username=os.environ["MQTT_USERNAME"],
                   mqtt_password=os.environ["MQTT_PASSWORD"],
                   database_url=os.environ.get("DATABASE_URL", ""),
                   gemini_api_key=os.environ.get("GEMINI_API_KEY", ""),
                   groq_api_key=os.environ.get("GROQ_API_KEY", ""),
                   voice_token=os.environ.get("VOICE_TOKEN", ""))
    if not cfg.mqtt_configured:
        raise ValueError("Set MQTT_HOST, MQTT_USERNAME and MQTT_PASSWORD")
    api = create_app(cfg)
    api.mount("/", StaticFiles(directory=Path(__file__).parent / "public", html=True))
    return ProtectedDashboard(api, os.environ["WEB_PASSWORD"], origin,
                              voice_token=os.environ.get("VOICE_TOKEN", ""))


if __name__ == "__main__":
    # Without this, Python drops app INFO messages and Render Logs shows none of them.
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    uvicorn.run(build(), host="0.0.0.0", port=int(os.environ.get("PORT", "10000")))
