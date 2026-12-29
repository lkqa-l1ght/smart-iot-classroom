"""Điều phối lệnh điều khiển thiết bị (đèn, quạt, chế độ AUTO/MANUAL, ngưỡng).
Đảm bảo tuần tự bằng asyncio.Lock, tự động đồng bộ ngưỡng đã lưu khi ESP32 kết nối lại,
và chặn lệnh bật/tắt thủ công nếu ESP32 đang ở chế độ AUTO.
"""
import asyncio
import logging

from fastapi import HTTPException
from starlette.concurrency import run_in_threadpool

from .config import Settings
from .database import Database
from .mqtt_bridge import MqttBridge
from .schemas import ActuatorRequest, ModeRequest, ThresholdRequest


def failure(status: int, code: str, message: str) -> HTTPException:
    return HTTPException(status, detail={"code": code, "message": message})


# ======================== BỘ ĐIỀU PHỐI LỆNH & ĐỒNG BỘ NGƯỠNG ========================
class ActuatorControl:
    def __init__(self, settings: Settings, database: Database, mqtt: MqttBridge):
        self.settings = settings
        self.database = database
        self.mqtt = mqtt
        self.lock = asyncio.Lock()

    async def settings_snapshot(self) -> dict:
        saved = await run_in_threadpool(self.database.settings_for, self.settings.device_id)
        return saved or {
            "version": 0, "mode": "MANUAL",
            "temperature_threshold": self.settings.temperature_threshold,
            "light_threshold": self.settings.light_threshold,
        }

    async def synchronize(self) -> None:
        while True:
            await asyncio.sleep(5)
            if not self.mqtt.heartbeat or self.lock.locked():
                continue
            try:
                async with self.lock:
                    state = await self.current_state()
                    if not state["settings_synced"]:
                        saved = await self.settings_snapshot()
                        await self.configure(state, saved, preserve=True)
            except HTTPException as exc:
                logging.getLogger(__name__).warning("Settings sync deferred: %s", exc.detail)
            except Exception:
                logging.getLogger(__name__).exception("Failed to synchronize settings")

    async def configure(self, state: dict, settings: dict, preserve: bool, manual=False) -> dict:
        version = max(state["settings_version"], settings["version"]) + 1
        if version > 4294967295:
            raise failure(409, "settings_version_limit", "Phiên bản cấu hình đã đạt giới hạn.")
        fields = {
            "type": "apply_settings", "settings_version": version,
            "mode": state["mode"] if preserve else settings["mode"],
            "only_if_manual": manual, "preserve_mode": preserve,
            "temperature_threshold": settings["temperature_threshold"],
            "light_threshold": settings["light_threshold"],
        }
        reply = await self.exchange(state["session_id"], fields)
        if (not reply["settings_synced"] or reply["settings_version"] != version
                or (not preserve and reply["mode"] != fields["mode"])):
            raise failure(409, "settings_required", "ESP32 chưa xác nhận cấu hình yêu cầu.")
        return reply

    async def apply(self, request: ActuatorRequest | ModeRequest | ThresholdRequest) -> dict:
        if self.lock.locked():
            raise failure(409, "command_pending", "ESP32 đang xử lý một lệnh khác.")

        async with self.lock:
            state = await self.current_state()
            if isinstance(request, ActuatorRequest):
                if state["mode"] != "MANUAL":
                    raise failure(409, "auto_mode", "Chuyển ESP32 sang MANUAL để điều khiển.")
                if not state["settings_synced"]:
                    await self.configure(state, await self.settings_snapshot(), preserve=True, manual=True)
                reply = await self.exchange(state["session_id"], {
                    "type": "set_actuator", **request.model_dump(),
                })
            else:
                settings = await self.settings_snapshot()
                settings.update(request.model_dump())
                reply = await self.configure(state, settings, preserve=isinstance(request, ThresholdRequest))
            return {"command_id": reply["command_id"], "result": reply["result"], "state": reply}

    async def current_state(self) -> dict:
        connected_at = self.mqtt.connected_at
        if connected_at is None:
            raise failure(503, "mqtt_offline", "Backend chưa kết nối MQTT.")
        snapshot = await run_in_threadpool(
            self.database.device_state, self.settings.device_id, connected_at
        )
        if not snapshot["state_current"] or self.mqtt.connected_at != connected_at:
            raise failure(503, "device_unavailable", "Chưa có trạng thái mới từ ESP32.")
        return snapshot["state"]

    async def exchange(self, session_id: str, fields: dict) -> dict:
        try:
            reply = await self.mqtt.exchange(session_id, fields)
        except ConnectionError as exc:
            raise failure(503, "device_unavailable", "Kết nối hoặc phiên ESP32 đã thay đổi.") from exc
        except TimeoutError as exc:
            raise failure(504, "ack_timeout", "Hết thời gian chờ ESP32 xác nhận lệnh.") from exc
        if reply["result"] != "applied":
            messages = {
                "auto_mode": "Chọn MANUAL trên web hoặc trong menu OLED để điều khiển.",
                "expired": "ESP32 nhận được lệnh sau khi lệnh hết hạn.",
                "busy": "ESP32 đang bận.",
                "settings_required": "ESP32 chưa đồng bộ cấu hình.",
                "stale_settings": "Cấu hình đã thay đổi. Hãy thử lại.",
                "invalid": "ESP32 từ chối lệnh không hợp lệ.",
            }
            raise failure(409, reply["result"], messages[reply["result"]])
        return reply
