"""Tầng cơ sở dữ liệu (SQLAlchemy 2.0) hỗ trợ cả Neon PostgreSQL và SQLite.
Gồm 4 bảng: devices (trạng thái ESP32), device_settings (ngưỡng & chế độ),
device_commands (nhật ký lệnh điều khiển), sensor_readings (lịch sử cảm biến).
"""
from pathlib import Path
from time import time
from typing import Any

from sqlalchemy import (
    JSON, BigInteger, ForeignKey, Index, String, URL, UniqueConstraint,
    create_engine, event, inspect, select,
)
from sqlalchemy.dialects.postgresql import insert as pg_insert
from sqlalchemy.dialects.sqlite import insert as sqlite_insert
from sqlalchemy.orm import DeclarativeBase, Mapped, mapped_column, sessionmaker

from .schemas import DeviceState, Status, Telemetry


HEARTBEAT_TIMEOUT_SECONDS = 16


class Base(DeclarativeBase):
    pass


# ======================== 1. ĐỊNH NGHĨA 4 BẢNG CƠ SỞ DỮ LIỆU ========================
# Bảng devices: lưu trạng thái online, phiên hoạt động và JSON trạng thái thiết bị mới nhất.
class Device(Base):
    __tablename__ = "devices"

    device_id: Mapped[str] = mapped_column(String(32), primary_key=True)
    name: Mapped[str]
    online: Mapped[bool] = mapped_column(default=False)
    session_id: Mapped[str | None]
    last_seen: Mapped[float | None]
    state: Mapped[dict[str, Any] | None] = mapped_column(JSON)

    def status(self, connected_at: float | None) -> dict[str, Any]:
        online = (
            connected_at is not None
            and self.online
            and self.last_seen is not None
            and self.last_seen >= connected_at
            and time() - self.last_seen < HEARTBEAT_TIMEOUT_SECONDS
        )
        return {
            "device_id": self.device_id,
            "name": self.name,
            "online": online,
            "session_id": self.session_id,
            "last_seen": self.last_seen,
        }


# Bảng device_settings: lưu ngưỡng nhiệt độ, ánh sáng và chế độ AUTO/MANUAL.
class DeviceSettings(Base):
    __tablename__ = "device_settings"
    device_id: Mapped[str] = mapped_column(ForeignKey("devices.device_id"), primary_key=True)
    temperature_threshold: Mapped[float]
    light_threshold: Mapped[float]
    mode: Mapped[str]
    version: Mapped[int]


# Bảng device_commands: lưu nhật ký lệnh điều khiển từ Web xuống ESP32 và trạng thái xác nhận.
class Command(Base):
    __tablename__ = "device_commands"
    command_id: Mapped[str] = mapped_column(primary_key=True)
    device_id: Mapped[str] = mapped_column(ForeignKey("devices.device_id"), index=True)
    session_id: Mapped[str]
    payload: Mapped[dict] = mapped_column(JSON)
    execution_status: Mapped[str]
    timestamp: Mapped[float]
    confirmed_at: Mapped[float | None]


# Bảng sensor_readings: lưu lịch sử đo nhiệt độ, độ ẩm, ánh sáng, mức âm thanh mỗi 5 giây.
class Reading(Base):
    __tablename__ = "sensor_readings"
    __table_args__ = (
        UniqueConstraint("device_id", "boot_id", "seq"),
        Index("ix_sensor_readings_device_timestamp", "device_id", "timestamp", "id"),
    )

    id: Mapped[int] = mapped_column(primary_key=True)
    device_id: Mapped[str] = mapped_column(ForeignKey("devices.device_id"))
    boot_id: Mapped[str]
    seq: Mapped[int]
    temperature: Mapped[float]
    humidity: Mapped[float]
    light: Mapped[float]
    mic_dbfs: Mapped[float | None]
    timestamp: Mapped[int] = mapped_column(BigInteger)
    timestamp_source: Mapped[str]
    received_at: Mapped[float]

    def snapshot(self) -> dict[str, Any]:
        return {
            "device_id": self.device_id,
            "boot_id": self.boot_id,
            "seq": self.seq,
            "temperature": self.temperature,
            "humidity": self.humidity,
            "light": self.light,
            "mic_dbfs": self.mic_dbfs,
            "timestamp": self.timestamp,
            "timestamp_source": self.timestamp_source,
            "received_at": self.received_at,
        }


# ======================== 2. LỚP TRUY VẤN & KHỞI TẠO CSDL ========================
class Database:
    def __init__(self, target: str | URL | Path):
        if isinstance(target, Path):
            self.path: Path | None = target
            url: str | URL = URL.create("sqlite", database=str(target))
        else:
            self.path = None
            url = target

        engine_kwargs: dict[str, Any] = {}
        url_text = str(url)
        if not url_text.startswith("sqlite"):
            engine_kwargs["pool_pre_ping"] = True
            engine_kwargs["pool_recycle"] = 300
        elif self.path is None and isinstance(url, URL) and url.database:
            self.path = Path(url.database)

        self.engine = create_engine(url, **engine_kwargs)
        self.is_sqlite = self.engine.dialect.name == "sqlite"
        self.sessions = sessionmaker(self.engine)

        if self.is_sqlite:
            @event.listens_for(self.engine, "connect")
            def enable_foreign_keys(connection, _record):
                connection.execute("PRAGMA foreign_keys=ON")

    def _insert(self, model):
        return (sqlite_insert if self.is_sqlite else pg_insert)(model)

    def initialize(self, device_id: str) -> None:
        if self.is_sqlite:
            if self.path is not None:
                self.path.parent.mkdir(parents=True, exist_ok=True)
            with self.engine.connect() as connection:
                connection.exec_driver_sql("PRAGMA journal_mode=WAL")
        Base.metadata.create_all(self.engine)
        existing_columns = {col["name"] for col in inspect(self.engine).get_columns("sensor_readings")}
        if "mic_dbfs" not in existing_columns:
            with self.engine.begin() as connection:
                connection.exec_driver_sql("ALTER TABLE sensor_readings ADD COLUMN mic_dbfs REAL")
        with self.sessions.begin() as session:
            session.query(Command).filter_by(device_id=device_id, execution_status="pending").update(
                {"execution_status": "interrupted"}
            )
            session.execute(
                self._insert(Device)
                .values(device_id=device_id, name="ESP32 phòng học")
                .on_conflict_do_nothing(index_elements=["device_id"])
            )

    def begin_command(self, device_id: str, payload: dict) -> None:
        with self.sessions.begin() as session:
            session.add(Command(
                device_id=device_id, command_id=payload["command_id"],
                session_id=payload["session_id"], payload=payload,
                execution_status="pending", timestamp=time(),
            ))

    def mark_unconfirmed(self, command_id: str, reason: str) -> None:
        with self.sessions.begin() as session:
            session.query(Command).filter_by(command_id=command_id, execution_status="pending").update(
                {"execution_status": reason}
            )

    def commands(self, device_id: str, limit: int) -> list[dict]:
        with self.sessions() as session:
            query = select(Command).where(Command.device_id == device_id).order_by(
                Command.timestamp.desc()
            ).limit(limit)
            return [
                {**row.payload, "execution_status": row.execution_status,
                 "timestamp": row.timestamp, "confirmed_at": row.confirmed_at}
                for row in session.scalars(query)
            ]

    def settings_for(self, device_id: str) -> dict | None:
        with self.sessions() as session:
            row = session.get(DeviceSettings, device_id)
            if row is None:
                return None
            return {"temperature_threshold": row.temperature_threshold,
                    "light_threshold": row.light_threshold, "version": row.version,
                    "mode": row.mode}

    def save_telemetry(self, message: Telemetry, received_at: float) -> dict | None:
        values = message.model_dump()
        values["timestamp_source"] = "device" if message.timestamp is not None else "server"
        values["timestamp"] = message.timestamp if message.timestamp is not None else int(received_at)
        values["received_at"] = received_at
        with self.sessions.begin() as session:
            result = session.execute(
                self._insert(Reading).values(**values).on_conflict_do_nothing(
                    index_elements=["device_id", "boot_id", "seq"]
                )
            )
        return values if result.rowcount else None

    def save_status(
        self, message: Status, received_at: float, connected_at: float | None
    ) -> dict | None:
        with self.sessions.begin() as session:
            device = session.get_one(Device, message.device_id)
            if message.online:
                if device.session_id != message.session_id:
                    device.state = None
                device.session_id = message.session_id
                device.last_seen = received_at
            elif device.session_id != message.session_id:
                return None
            device.online = message.online
            return device.status(connected_at)

    def save_state(self, message: DeviceState, received_at: float) -> dict | None:
        with self.sessions.begin() as session:
            device = session.get_one(Device, message.device_id)
            previous = device.state
            if not device.online or device.session_id != message.session_id:
                return None
            if previous and previous["state_seq"] >= message.state_seq:
                return None
            device.state = {**message.model_dump(exclude_none=True), "received_at": received_at}
            if message.command_id and message.result:
                command = session.get(Command, message.command_id)
                if (command and command.device_id == message.device_id
                        and command.session_id == message.session_id and command.confirmed_at is None):
                    command.confirmed_at = received_at
                    command.execution_status = message.result
                    payload = command.payload
                    if (payload["type"] == "apply_settings" and message.result == "applied"
                            and message.settings_synced and message.settings_version == payload["settings_version"]):
                        session.merge(DeviceSettings(
                            device_id=message.device_id, version=message.settings_version,
                            mode=message.mode, temperature_threshold=payload["temperature_threshold"],
                            light_threshold=payload["light_threshold"],
                        ))
            saved = session.get(DeviceSettings, message.device_id)
            if saved and message.settings_synced and saved.version == message.settings_version:
                saved.mode = message.mode
            return device.state

    def device_status(self, device_id: str, connected_at: float | None) -> dict:
        with self.sessions() as session:
            return session.get_one(Device, device_id).status(connected_at)

    def device_state(self, device_id: str, connected_at: float | None) -> dict:
        with self.sessions() as session:
            device = session.get_one(Device, device_id)
            status = device.status(connected_at)
            state = device.state
            state_current = (
                status["online"]
                and connected_at is not None
                and state is not None
                and state["session_id"] == status["session_id"]
                and state["received_at"] >= connected_at
                and time() - state["received_at"] < HEARTBEAT_TIMEOUT_SECONDS
            )
            return {**status, "state": state, "state_current": state_current}

    def latest_reading(self, device_id: str) -> dict | None:
        with self.sessions() as session:
            reading = session.scalar(
                select(Reading).where(Reading.device_id == device_id)
                .order_by(Reading.id.desc()).limit(1)
            )
            return reading.snapshot() if reading else None

    def history(
        self, device_id: str, start: int | None, end: int | None, limit: int
    ) -> list[dict]:
        query = select(Reading).where(Reading.device_id == device_id)
        if start is not None:
            query = query.where(Reading.timestamp >= start)
        if end is not None:
            query = query.where(Reading.timestamp <= end)
        query = query.order_by(Reading.timestamp.desc(), Reading.id.desc()).limit(limit)
        with self.sessions() as session:
            return [reading.snapshot() for reading in reversed(session.scalars(query).all())]
