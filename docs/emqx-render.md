# Điều khiển phòng học qua Internet (EMQX Cloud + Render)

Hệ thống kết nối ESP32 qua Wi-Fi tới **EMQX Cloud Serverless (MQTT TLS cổng 8883)** và điều khiển từ điện thoại qua web triển khai trên **Render**, không cần bật laptop. Khi mất Internet, vẫn điều khiển trực tiếp bằng joystick và màn hình OLED trên mạch.

## 1. Tạo broker EMQX Cloud Serverless

1. Vào [EMQX Cloud](https://www.emqx.com/en/cloud), đăng ký tài khoản và tạo project mới.
2. Tạo deployment **Serverless**, chọn khu vực và chờ trạng thái **Running**.
3. Trong trang **Overview** của broker, sao chép dòng **Address**. Dùng cổng MQTT TLS **8883**. [Thông số kết nối EMQX Cloud Serverless](https://docs.emqx.com/en/cloud/latest/connect_to_deployments/deploy_mqtt_broker.html#serverless-deployment)
4. Mở **Access Control → Client Authentication** và tạo hai tài khoản riêng.
   - `esp32_01` + mật khẩu riêng
   - `backend` + một mật khẩu riêng khác

## 2. Cấu hình và nạp ESP32

1. Nếu chưa có `secrets.h`, sao chép [secrets.example.h](../firmware/classroom_local/secrets.example.h) thành `secrets.h` trong cùng thư mục. Điền thông tin Wi-Fi và EMQX Cloud vào bản cục bộ.

```cpp
constexpr char kWifiSsid[] = "TEN_WIFI_2_4GHZ";
constexpr char kWifiPassword[] = "MAT_KHAU_WIFI";
constexpr char kBrokerHost[] = "ADDRESS_CUA_EMQX_CLOUD";
constexpr unsigned kBrokerPort = 8883;
constexpr char kBrokerUser[] = "esp32_01";
constexpr char kBrokerPassword[] = "MAT_KHAU_MQTT_ESP32";
constexpr char kNtpServer[] = "pool.ntp.org";
```

Nếu dùng giọng nói trên ESP32, đặt `kVoiceApiUrl` thành URL HTTPS đầy đủ của `/api/voice/audio` trên Render và `kVoiceToken` bằng giá trị `VOICE_TOKEN` trên Render.

2. Mở [classroom_local.ino](../firmware/classroom_local/classroom_local.ino) trong Arduino IDE (hoặc nạp qua `arduino-cli`). Thiết lập:
   - **Arduino ESP32 core**: `3.3.12`
   - **Board**: `ESP32 Dev Module`
   - **Partition Scheme**: `Huge APP (3MB No OTA/1MB SPIFFS)`
   - **Libraries**: ArduinoJson 7, PubSubClient 2.8, Adafruit SH110X, Adafruit GFX và Adafruit BusIO
   - **Serial Monitor**: `115200 baud`
3. Nạp firmware, mở Serial Monitor và nhấn nút **EN** trên ESP32.
4. Chờ thấy lần lượt `Wi-Fi connected, IP ...` và `MQTT connected, session ...`. Cổng `8883` dùng TLS nên ESP32 cần đồng bộ thời gian NTP sau khi có Wi-Fi trước khi kết nối MQTT.

## 3. Đưa web lên GitHub và Render

1. Push repository dự án lên GitHub, gồm `Dockerfile` ở thư mục gốc, `backend/`, `frontend/` và lockfile. Nếu đang dùng repo triển khai riêng, chạy `python package_cloud.py` từ thư mục gốc rồi giải nén gói để cập nhật repo đó. Bản Docker build giao diện và tải mô hình Vosk.
2. Vào [Render Dashboard](https://dashboard.render.com/), đăng nhập bằng GitHub, chọn **New → Web Service** và chọn repository dự án.
   - **Region**: `Singapore`
   - **Runtime**: `Docker`
   - **Root Directory**: để trống
   - **Dockerfile Path**: `./Dockerfile`
   - **Instance Type**: `Free`
   - **Health Check Path**: `/healthz`
3. Điền các biến dưới đây trong **Environment Variables**.

| Biến | Giá trị |
| --- | --- |
| `MQTT_HOST` | Cùng Address EMQX Cloud của ESP32 |
| `MQTT_USERNAME` | `backend` |
| `MQTT_PASSWORD` | Mật khẩu tài khoản `backend` trên EMQX Cloud |
| `WEB_PASSWORD` | Mật khẩu đăng nhập web (ít nhất 16 ký tự ASCII) |
| `DATABASE_URL` | *(Tùy chọn)* Chuỗi kết nối PostgreSQL (`postgresql://...`) để giữ lịch sử giữa các lần triển khai. Mặc định dùng SQLite trong container. |
| `VOICE_TOKEN` | *(Tùy chọn)* Mã xác thực khớp với `kVoiceToken` trên ESP32 khi dùng giọng nói |
| `GEMINI_API_KEY`, `GROQ_API_KEY` | *(Tùy chọn)* Khóa API cho các dịch vụ nhận dạng giọng nói |

4. Nhấn **Deploy Web Service**. Khi trạng thái là **Live**, mở link `https://<ten-dich-vu>.onrender.com`, đăng nhập với username `admin` và mật khẩu `WEB_PASSWORD`. [Docker trên Render](https://render.com/docs/docker)

## 4. Gắn PostgreSQL miễn phí (lưu dữ liệu vĩnh viễn)

- **Cách 1 — Neon PostgreSQL (khuyên dùng, miễn phí lâu dài)**: Vào [Neon](https://neon.tech/) → tạo project (chọn region Singapore) → copy **Connection string** dạng `postgresql://user:pass@host/neondb?sslmode=require` → dán vào biến môi trường `DATABASE_URL` trên Render → **Save, rebuild, and deploy**.
- **Cách 2 — Render Postgres**: Trên Render bấm **New → PostgreSQL** (Free, region Singapore) → copy **Internal Database URL** → dán vào `DATABASE_URL` của dịch vụ web `smart-classroom` *(lưu ý gói Free của Render Postgres hết hạn sau 30 ngày)*.

Backend sẽ tự tạo đủ 4 bảng (`devices`, `device_settings`, `device_commands`, `sensor_readings`) ngay lần khởi động đầu tiên.
