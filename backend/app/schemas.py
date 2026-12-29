"""Định nghĩa schema Pydantic kiểm tra chặt dữ liệu đầu vào cho API điều khiển
và các gói tin MQTT (Telemetry, Status, DeviceState) gửi từ ESP32.
"""
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator


UInt32 = Annotated[int, Field(ge=0, le=4294967295)]
UnixTimestamp = Annotated[int, Field(ge=1704067200, le=4102444800)]
SessionId = Annotated[str, Field(pattern=r"^[a-f0-9]{16}-[a-f0-9]{8}$")]


class ActuatorRequest(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid")
    actuator: Literal["led", "fan"]
    requested_state: bool


class ModeRequest(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid")
    mode: Literal["AUTO", "MANUAL"]


class ThresholdRequest(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid")
    temperature_threshold: float = Field(ge=-38, le=80, allow_inf_nan=False)
    light_threshold: float = Field(ge=0, le=54512, allow_inf_nan=False)


class DeviceMessage(BaseModel):
    model_config = ConfigDict(strict=True)
    device_id: str = Field(pattern=r"^[A-Za-z0-9_-]{1,32}$")


class Telemetry(DeviceMessage):
    boot_id: str = Field(pattern=r"^[a-f0-9]{16}$")
    seq: UInt32
    temperature: float = Field(ge=-40, le=85, allow_inf_nan=False)
    humidity: float = Field(ge=0, le=100, allow_inf_nan=False)
    light: float = Field(ge=0, allow_inf_nan=False)
    mic_dbfs: float | None = Field(default=None, ge=-144, le=0, allow_inf_nan=False)
    timestamp: UnixTimestamp | None


class Status(DeviceMessage):
    session_id: SessionId
    online: bool
    uptime_ms: int | None = Field(default=None, ge=0, le=9223372036854775807)

    @model_validator(mode="after")
    def check_heartbeat(self) -> "Status":
        if self.online and self.uptime_ms is None:
            raise ValueError("online heartbeat requires uptime_ms")
        return self


class DeviceState(DeviceMessage):
    session_id: SessionId
    state_seq: UInt32
    led: bool
    fan: bool
    mode: Literal["MANUAL", "AUTO"]
    settings_version: UInt32
    settings_synced: bool
    climate_ok: bool
    light_ok: bool
    yellow_status: Literal["on", "off", "starting", "normal", "warning", "sensor_error", "unknown"] = "unknown"
    command_id: str | None = Field(default=None, pattern=r"^[A-Za-z0-9_-]{1,36}$")
    result: Literal[
        "applied", "expired", "invalid", "settings_required",
        "stale_settings", "auto_mode", "busy",
    ] | None = None
