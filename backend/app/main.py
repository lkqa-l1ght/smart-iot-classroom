"""Ứng dụng FastAPI chính: định nghĩa toàn bộ REST API (trạng thái thiết bị, điều khiển,
giọng nói Web & ESP32, dữ liệu cảm biến/lịch sử) và kênh WebSocket thời gian thực /ws/realtime.
"""
import asyncio
import logging
import time
from contextlib import asynccontextmanager

from pydantic import BaseModel, Field
from fastapi import Depends, FastAPI, HTTPException, Query, Request, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import JSONResponse
from sqlalchemy.exc import SQLAlchemyError
from starlette.concurrency import run_in_threadpool

from .config import Settings
from .control import ActuatorControl
from .database import Database
from .mqtt_bridge import MqttBridge
from .schemas import ActuatorRequest, ModeRequest, ThresholdRequest
from .voice import load_voice_model, parse_voice_command, transcribe_wav


logger = logging.getLogger(__name__)


def create_app(settings: Settings | None = None) -> FastAPI:
    settings = settings or Settings()
    subscribers: set[asyncio.Queue] = set()

    def broadcast(event: dict) -> None:
        for queue in subscribers:
            if queue.full():
                queue.get_nowait()
            queue.put_nowait(event)

    # ======================== 1. VÒNG ĐỜI ỨNG DỤNG (CSDL + MQTT + ĐỒNG BỘ) ========================
    @asynccontextmanager
    async def lifespan(app: FastAPI):
        app.state.voice_model = await run_in_threadpool(load_voice_model)
        database = Database(settings.sqlalchemy_url)
        mqtt_bridge = MqttBridge(settings, database, broadcast)
        try:
            await run_in_threadpool(database.initialize, settings.device_id)
            app.state.database = database
            app.state.mqtt = mqtt_bridge
            app.state.control = ActuatorControl(settings, database, mqtt_bridge)
            mqtt_bridge.start()
            sync = asyncio.create_task(app.state.control.synchronize())
            try:
                yield
            finally:
                sync.cancel()
                await asyncio.gather(sync, return_exceptions=True)
        finally:
            await mqtt_bridge.stop()
            await run_in_threadpool(database.engine.dispose)

    app = FastAPI(title="Smart Classroom IoT", lifespan=lifespan)
    app.add_middleware(
        CORSMiddleware,
        allow_origins=settings.allowed_origins,
        allow_methods=["GET", "POST", "PUT"],
        allow_headers=["Accept", "Content-Type"],
    )

    @app.exception_handler(SQLAlchemyError)
    async def database_error(_request: Request, exc: SQLAlchemyError) -> JSONResponse:
        logger.error("Database operation failed", exc_info=exc)
        return JSONResponse({"detail": "Database unavailable"}, status_code=503)

    # ======================== 2. API TRẠNG THÁI & ĐIỀU KHIỂN THIẾT BỊ ========================
    @app.get("/api/health")
    def health(request: Request) -> dict:
        request.app.state.database.device_status(settings.device_id, None)
        return {
            "status": "ok",
            "mqtt_configured": settings.mqtt_configured,
            "mqtt_connected": request.app.state.mqtt.connected_at is not None,
        }

    @app.get("/api/devices/status")
    def device_status(request: Request) -> dict:
        return request.app.state.database.device_status(
            settings.device_id, request.app.state.mqtt.connected_at
        )

    @app.get("/api/devices")
    def devices(request: Request) -> list[dict]:
        return [device_status(request)]

    @app.get("/api/devices/state")
    def device_state(request: Request) -> dict:
        return request.app.state.database.device_state(
            settings.device_id, request.app.state.mqtt.connected_at
        )

    async def check_origin(request: Request) -> None:
        origin = request.headers.get("origin")
        if origin and origin not in settings.allowed_origins:
            raise HTTPException(status_code=403, detail="Origin is not allowed to send commands")

    @app.get("/api/settings/thresholds")
    async def thresholds(request: Request) -> dict:
        return await request.app.state.control.settings_snapshot()

    @app.get("/api/devices/commands")
    def commands(request: Request, limit: int = Query(default=20, ge=1, le=100)) -> list[dict]:
        return request.app.state.database.commands(settings.device_id, limit)

    @app.put("/api/devices/mode", dependencies=[Depends(check_origin)])
    async def change_mode(request: Request, command: ModeRequest) -> dict:
        return await request.app.state.control.apply(command)

    @app.put("/api/settings/thresholds", dependencies=[Depends(check_origin)])
    async def update_thresholds(request: Request, command: ThresholdRequest) -> dict:
        return await request.app.state.control.apply(command)

    @app.post("/api/devices/command", dependencies=[Depends(check_origin)])
    async def device_command(request: Request, command: ActuatorRequest) -> dict:
        return await request.app.state.control.apply(command)

    # ======================== 3. API ĐIỀU KHIỂN GIỌNG NÓI (WEB & ESP32) ========================
    class VoiceTextRequest(BaseModel):
        text: str = Field(min_length=1, max_length=200)

    @app.post("/api/voice/command", dependencies=[Depends(check_origin)])
    async def voice_text_command(request: Request, body: VoiceTextRequest) -> dict:
        command, summary = parse_voice_command(body.text)
        logger.info("Voice web transcript=%r -> %s", body.text, summary)
        if command is None:
            raise HTTPException(422, detail={"code": "unrecognized_voice", "message": summary})
        result = await request.app.state.control.apply(command)
        return {**result, "transcript": body.text.strip(), "action": summary}

    @app.post("/api/voice/audio")
    async def voice_audio_command(request: Request) -> dict:
        started = time.monotonic()
        wav_bytes = await request.body()
        # level / heap / largest block / previous error, reported by the ESP32.
        device = request.headers.get("x-device-audio", "-")[:100]
        logger.info("Voice audio received: %d bytes, device=%r", len(wav_bytes), device)
        if len(wav_bytes) <= 44 or len(wav_bytes) > 256 * 1024 or wav_bytes[:4] != b"RIFF":
            raise HTTPException(400, detail={"code": "invalid_audio", "message": "Âm thanh không hợp lệ (44 B – 256 KB)."})
        gemini_key = settings.gemini_api_key.get_secret_value()
        groq_key = settings.groq_api_key.get_secret_value()
        try:
            transcript = await run_in_threadpool(
                transcribe_wav, wav_bytes, gemini_key, groq_key, request.app.state.voice_model
            )
        except RuntimeError as exc:
            logger.warning("Voice STT failed: %s", exc)
            raise HTTPException(502, detail={"code": "stt_failed", "message": str(exc)}) from exc
        command, summary = parse_voice_command(transcript)
        logger.info("Voice transcript=%r -> %s (%.0f ms)", transcript, summary, (time.monotonic() - started) * 1000)
        if command is None:
            raise HTTPException(422, detail={"code": "unrecognized_voice", "message": summary, "transcript": transcript})
        return {
            "result": "ok",
            "actuator": command.actuator,
            "requested_state": command.requested_state,
            "transcript": transcript,
            "action": summary,
        }

    # ======================== 4. API DỮ LIỆU CẢM BIẾN & LỊCH SỬ ========================
    @app.get("/api/sensors/latest")
    def latest_reading(request: Request) -> dict:
        reading = request.app.state.database.latest_reading(settings.device_id)
        if reading is None:
            raise HTTPException(status_code=404, detail="No sensor readings yet")
        return reading

    @app.get("/api/sensors/history")
    def sensor_history(
        request: Request,
        start: int | None = Query(default=None, ge=0),
        end: int | None = Query(default=None, ge=0),
        limit: int = Query(default=120, ge=1, le=1000),
    ) -> list[dict]:
        if start is not None and end is not None and start > end:
            raise HTTPException(status_code=422, detail="start must be <= end")
        return request.app.state.database.history(settings.device_id, start, end, limit)

    # ======================== 5. KÊNH WEBSOCKET ĐỒNG BỘ THỜI GIAN THỰC ========================
    @app.websocket("/ws/realtime")
    async def realtime(socket: WebSocket) -> None:
        origin = socket.headers.get("origin")
        if origin and origin not in settings.allowed_origins:
            await socket.close(code=1008)
            return
        await socket.accept()
        queue: asyncio.Queue = asyncio.Queue(maxsize=64)
        subscribers.add(queue)

        async def send_events() -> None:
            while True:
                await socket.send_json(await queue.get())

        async def watch_disconnect() -> None:
            while (await socket.receive())["type"] != "websocket.disconnect":
                pass

        tasks = [asyncio.create_task(send_events()), asyncio.create_task(watch_disconnect())]
        try:
            done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for task in done:
                task.result()
        except WebSocketDisconnect:
            pass
        finally:
            subscribers.discard(queue)
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)

    return app


app = create_app()
