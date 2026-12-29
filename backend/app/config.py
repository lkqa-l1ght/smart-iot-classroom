"""Cấu hình ứng dụng Backend: đọc biến môi trường cho MQTT TLS, PostgreSQL/SQLite,
ngưỡng tự động mặc định và khóa API nhận dạng giọng nói (Gemini / Groq).
"""
from pathlib import Path

from pydantic import Field, SecretStr
from pydantic_settings import BaseSettings, SettingsConfigDict
from sqlalchemy import URL


BACKEND_DIR = Path(__file__).resolve().parents[1]


class Settings(BaseSettings):
    model_config = SettingsConfigDict(
        env_file=BACKEND_DIR / ".env", env_file_encoding="utf-8"
    )

    # --- Cấu hình kết nối MQTT Broker (EMQX Cloud TLS cổng 8883) ---
    mqtt_host: str = ""
    mqtt_port: int = Field(default=8883, ge=1, le=65535)
    mqtt_tls: bool = True
    mqtt_username: str = "backend"
    mqtt_password: SecretStr = SecretStr("")
    device_id: str = Field(default="esp32_01", pattern=r"^[A-Za-z0-9_-]{1,32}$")

    # --- Cấu hình cơ sở dữ liệu (ưu tiên DATABASE_URL PostgreSQL, fallback SQLite) ---
    database_url: str = ""
    database_path: Path = Path("data/classroom.sqlite3")

    # --- Cấu hình web & ngưỡng tự động mặc định ---
    cors_origins: str = "http://localhost:5173,http://127.0.0.1:5173"
    temperature_threshold: float = Field(default=28.0, ge=-38, le=80)
    light_threshold: float = Field(default=200.0, ge=0, le=54512)

    # --- Cấu hình nhận dạng giọng nói (Gemini API / Groq Whisper & mã xác thực ESP32) ---
    gemini_api_key: SecretStr = SecretStr("")
    groq_api_key: SecretStr = SecretStr("")
    voice_token: SecretStr = SecretStr("")

    @property
    def mqtt_configured(self) -> bool:
        return bool(self.mqtt_host and self.mqtt_username and self.mqtt_password.get_secret_value())

    @property
    def sqlite_path(self) -> Path:
        return BACKEND_DIR / self.database_path

    @property
    def sqlalchemy_url(self) -> str | URL:
        raw = self.database_url.strip()
        if not raw:
            return URL.create("sqlite", database=str(self.sqlite_path))
        if raw.startswith("postgres://"):
            return "postgresql+psycopg://" + raw.removeprefix("postgres://")
        if raw.startswith("postgresql://"):
            return "postgresql+psycopg://" + raw.removeprefix("postgresql://")
        return raw

    @property
    def allowed_origins(self) -> list[str]:
        return [origin.strip() for origin in self.cors_origins.split(",") if origin.strip()]
