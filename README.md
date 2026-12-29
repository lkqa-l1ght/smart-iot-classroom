# Phòng học thông minh với ESP32, EMQX Cloud và Render

Mô hình phòng học thông minh đo nhiệt độ, độ ẩm (AHT20), ánh sáng (TEMT6000) và mức âm thanh (mic I²S) mỗi 5 giây. ESP32 điều khiển đèn trắng và quạt theo ngưỡng tự động (`AUTO`) hoặc thủ công (`MANUAL`) từ joystick + màn hình OLED trên mạch và từ điện thoại qua Internet. Đèn vàng sáng khi ở chế độ `AUTO` và tắt khi ở `MANUAL`.

## Kiến trúc vận hành

```text
ESP32 ◄── MQTT TLS (8883) ──► EMQX Cloud (MQTT Broker) ◄── MQTT TLS (8883) ──► Backend FastAPI (Render) ◄── HTTPS/WS ──► Điện thoại / Trình duyệt
```

- **Không cần bật laptop**: ESP32 kết nối Wi-Fi tới EMQX Cloud (MQTT TLS cổng `8883`), điện thoại truy cập dashboard HTTPS trên Render qua Wi-Fi hoặc 4G/5G.
- **Lưu ngưỡng khi mất điện**: ESP32 lưu ngưỡng nhiệt độ và ánh sáng vào bộ nhớ Flash (`Preferences`).
- **Khi mất Internet**: vẫn xem cảm biến và điều khiển trực tiếp bằng joystick + màn hình OLED trên mạch.

## Cấu trúc thư mục

- `firmware/classroom_local/`: Mã nguồn ESP32 (Arduino core 3.3.12, `ESP32 Dev Module`, phân vùng `Huge APP`).
- `backend/`: API FastAPI, cầu nối MQTT TLS (`paho-mqtt`) và lưu trữ SQLite (`SQLAlchemy`).
- `frontend/`: Giao diện React + Vite + Recharts (hiển thị cảm biến, điều khiển thiết bị, biểu đồ lịch sử).
- `Dockerfile`: Build dashboard và backend để triển khai từ thư mục gốc repository.
- `docs/`: [Kiến trúc hệ thống](docs/architecture.md), [đấu dây ESP32](docs/hardware.md) và [cấu hình mic I²S](docs/mic.md).

## Triển khai từ GitHub

1. Lấy địa chỉ broker EMQX Cloud và tạo hai tài khoản MQTT riêng cho ESP32 và backend. [Cấu hình EMQX Cloud](docs/emqx-render.md#1-tạo-broker-emqx-cloud-serverless)
2. Sao chép `firmware/classroom_local/secrets.example.h` thành `secrets.h`. Điền Wi-Fi, địa chỉ broker và tài khoản ESP32, sau đó nạp sketch. [Cấu hình ESP32](docs/emqx-render.md#2-cấu-hình-và-nạp-esp32)
3. Kết nối repository với Render Web Service dùng Docker. Khai báo tài khoản MQTT của backend, mật khẩu web và token cần dùng trong **Environment Variables**. [Triển khai Render](docs/emqx-render.md#3-đưa-web-lên-github-và-render)
4. Mở URL HTTPS của Render, đăng nhập bằng tài khoản `admin` và đợi dashboard nhận số đo từ ESP32. [Vận hành trên mạch thật](docs/real-hardware-guide.md)

## Phát triển trên máy tính

FastAPI và Vite có thể chạy trên máy tính để phát triển giao diện. Backend vẫn kết nối EMQX Cloud qua TLS. [Chạy backend](backend/README.md#chạy-trên-windows) · [Chạy frontend](frontend/README.md#chạy-trên-windows)

Các file cấu hình mẫu, mã nguồn và lockfile được commit. `.env`, `secrets.h`, dữ liệu SQLite, mô hình Vosk cục bộ, thư mục phụ thuộc và thư mục build được Git bỏ qua.
