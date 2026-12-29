"""Cầu nối MQTT TLS (paho-mqtt) giữa Backend FastAPI và EMQX Cloud.
- Nhận gói tin telemetry / state / status từ ESP32, kiểm tra Pydantic schema, lưu DB và đẩy WebSocket.
- Gửi lệnh điều khiển (topic command) xuống ESP32 kèm command_id, TTL và đợi gói ACK xác nhận.
"""
import asyncio
import json
import logging
from collections.abc import Callable
from dataclasses import dataclass
from time import monotonic, time
from uuid import uuid4

import paho.mqtt.client as mqtt
from pydantic import ValidationError
from sqlalchemy.exc import SQLAlchemyError
from starlette.concurrency import run_in_threadpool

from .config import Settings
from .database import Database
from .schemas import DeviceState, Status, Telemetry


logger = logging.getLogger(__name__)

COMMAND_TTL_MS = 8000  # Firmware measures this from the last reported uptime.
MAX_COMMAND_HEARTBEAT_AGE = 6.0
ACK_HEARTBEAT_GRACE = 5.5  # Periodic state repeats the latest command result.
SCHEMAS = {"telemetry": Telemetry, "status": Status, "state": DeviceState}


@dataclass(frozen=True)
class Heartbeat:
    session_id: str
    uptime_ms: int
    received_monotonic: float


@dataclass(frozen=True)
class PendingCommand:
    session_id: str
    command_id: str
    reply: asyncio.Future[dict]


# ======================== LỚP CẦU NỐI MQTT TLS ========================
class MqttBridge:
    def __init__(self, settings: Settings, database: Database, broadcast: Callable[[dict], None]):
        self.settings = settings
        self.database = database
        self.broadcast = broadcast
        self.connected_at: float | None = None
        self.heartbeat: Heartbeat | None = None
        self.pending: PendingCommand | None = None
        self.loop = asyncio.get_running_loop()
        self.inbox: asyncio.Queue[tuple[str, bytes, float, float]] = asyncio.Queue(maxsize=128)
        self.worker: asyncio.Task | None = None
        prefix = f"classroom/{settings.device_id}"
        self.topics = {f"{prefix}/{stream}": stream for stream in SCHEMAS}
        self.command_topic = f"{prefix}/command"

        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv311)
        if settings.mqtt_tls or settings.mqtt_port == 8883:
            self.client.tls_set()
        self.client.username_pw_set(settings.mqtt_username, settings.mqtt_password.get_secret_value())
        self.client.reconnect_delay_set(min_delay=1, max_delay=15)
        self.client.on_connect = self.on_connect
        self.client.on_connect_fail = self.on_connect_fail
        self.client.on_subscribe = self.on_subscribe
        self.client.on_disconnect = self.on_disconnect
        self.client.on_message = self.on_message

    def start(self) -> None:
        if not self.settings.mqtt_configured:
            logger.info("MQTT inactive until MQTT_USERNAME and MQTT_PASSWORD are set")
            return
        self.worker = self.loop.create_task(self.consume())
        self.client.connect_async(self.settings.mqtt_host, self.settings.mqtt_port, keepalive=20)
        self.client.loop_start()

    async def stop(self) -> None:
        if self.worker is None:
            return
        await run_in_threadpool(self.stop_network)
        await self.inbox.join()
        self.worker.cancel()
        await asyncio.gather(self.worker, return_exceptions=True)

    def stop_network(self) -> None:
        self.client.disconnect()
        self.client.loop_stop()

    # --- Callback sự kiện kết nối / đăng ký topic / nhận bản tin MQTT ---
    def on_connect(self, client, _userdata, _flags, reason, _properties) -> None:
        if reason.is_failure:
            logger.warning("MQTT connection rejected: %s", reason)
            return
        result, _ = client.subscribe([(topic, 1) for topic in self.topics])
        if result != mqtt.MQTT_ERR_SUCCESS:
            logger.warning("Could not subscribe to MQTT streams: %s", mqtt.error_string(result))

    def on_connect_fail(self, _client, _userdata) -> None:
        logger.warning("MQTT broker unavailable; Paho will retry")

    def on_subscribe(self, _client, _userdata, _mid, reasons, _properties) -> None:
        if len(reasons) != len(self.topics) or any(reason.is_failure for reason in reasons):
            logger.warning("MQTT broker did not grant all classroom subscriptions")
            return
        self.loop.call_soon_threadsafe(self.set_connection, time())

    def on_disconnect(self, _client, _userdata, _flags, reason, _properties) -> None:
        if reason.is_failure:
            logger.warning("MQTT disconnected: %s", reason)
        self.loop.call_soon_threadsafe(self.set_connection, None)

    def set_connection(self, connected_at: float | None) -> None:
        self.connected_at = connected_at
        self.heartbeat = None
        self.interrupt_command()
        self.broadcast({"type": "mqtt", "data": {"connected": connected_at is not None}})

    def on_message(self, _client, _userdata, message) -> None:
        stream = self.topics.get(message.topic)
        # Retained status can belong to a previous receiver connection.
        if stream and not message.retain and len(message.payload) <= 511:
            self.loop.call_soon_threadsafe(
                self.enqueue, (stream, message.payload, time(), monotonic())
            )

    def enqueue(self, item: tuple[str, bytes, float, float]) -> None:
        try:
            self.inbox.put_nowait(item)
        except asyncio.QueueFull:
            logger.warning("MQTT inbox is full; dropped one %s packet", item[0])

    # --- Vòng lặp nền xử lý gói tin đến, lưu DB và phát sự kiện WebSocket ---
    async def consume(self) -> None:
        while True:
            stream, payload, received_at, received_monotonic = await self.inbox.get()
            try:
                message = SCHEMAS[stream].model_validate_json(payload)
                if message.device_id != self.settings.device_id:
                    logger.warning("MQTT payload device_id does not match configured topic")
                    continue
                data = await run_in_threadpool(self.store, message, received_at, self.connected_at)
                if data is not None:
                    if self.connected_at is not None and received_at >= self.connected_at:
                        if isinstance(message, Status):
                            self.update_heartbeat(message, received_monotonic)
                        elif isinstance(message, DeviceState):
                            self.resolve_command(message, data)
                    self.broadcast({"type": stream, "data": data})
            except ValidationError as exc:
                logger.warning("Invalid MQTT %s packet: %s", stream, exc.errors(include_input=False))
            except SQLAlchemyError:
                logger.exception("Could not store MQTT %s packet", stream)
            finally:
                self.inbox.task_done()

    def store(
        self, message: Telemetry | Status | DeviceState,
        received_at: float, connected_at: float | None,
    ) -> dict | None:
        if isinstance(message, Telemetry):
            return self.database.save_telemetry(message, received_at)
        if isinstance(message, Status):
            return self.database.save_status(message, received_at, connected_at)
        return self.database.save_state(message, received_at)

    def update_heartbeat(self, status: Status, received_monotonic: float) -> None:
        if not status.online or (self.pending and self.pending.session_id != status.session_id):
            self.interrupt_command()
        self.heartbeat = (
            Heartbeat(status.session_id, status.uptime_ms, received_monotonic)
            if status.online and status.uptime_ms is not None else None
        )

    def interrupt_command(self) -> None:
        if self.pending and not self.pending.reply.done():
            self.pending.reply.set_exception(ConnectionError("MQTT connection or ESP32 session lost"))

    def resolve_command(self, message: DeviceState, data: dict) -> None:
        pending = self.pending
        if (
            pending and not pending.reply.done() and message.result
            and message.session_id == pending.session_id
            and message.command_id == pending.command_id
        ):
            pending.reply.set_result(data)

    # --- Gửi lệnh xuống ESP32 qua topic command và chờ xác nhận (ACK) ---
    async def exchange(self, session_id: str, fields: dict) -> dict:
        heartbeat = self.heartbeat
        if self.connected_at is None or heartbeat is None or heartbeat.session_id != session_id:
            raise ConnectionError("No live heartbeat for this ESP32 session")
        age = monotonic() - heartbeat.received_monotonic
        if age > MAX_COMMAND_HEARTBEAT_AGE:
            raise ConnectionError("Latest ESP32 heartbeat is too old to send a command")

        command_id = uuid4().hex
        payload = {
            **fields,
            "session_id": session_id,
            "command_id": command_id,
            "expires_uptime_ms": heartbeat.uptime_ms + COMMAND_TTL_MS,
        }
        reply = self.loop.create_future()
        await run_in_threadpool(self.database.begin_command, self.settings.device_id, payload)
        self.pending = PendingCommand(session_id, command_id, reply)
        try:
            if self.heartbeat is None or self.heartbeat.session_id != session_id:
                raise ConnectionError("Session lost before publish")
            info = self.client.publish(
                self.command_topic, json.dumps(payload, separators=(",", ":")), qos=1, retain=False
            )
            if info.rc != mqtt.MQTT_ERR_SUCCESS:
                raise ConnectionError("MQTT could not publish the command")
            # A delayed ACK can arrive with the next periodic state after application.
            return await asyncio.wait_for(reply, COMMAND_TTL_MS / 1000 - age + ACK_HEARTBEAT_GRACE)
        except (TimeoutError, ConnectionError, asyncio.CancelledError) as exc:
            reason = "timeout" if isinstance(exc, TimeoutError) else "interrupted"
            await run_in_threadpool(self.database.mark_unconfirmed, command_id, reason)
            raise
        finally:
            self.pending = None
