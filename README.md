# Smart Classroom IoT

Hệ thống phòng học thông minh dùng **ESP32**, **FastAPI**, **React** và **MQTT (EMQX Cloud)**.

## Tính năng chính

- Đo nhiệt độ, độ ẩm (AHT20), ánh sáng (TEMT6000) và âm thanh (mic I²S INMP441) mỗi 5 giây.
- Điều khiển đèn trắng và quạt ở 2 chế độ `AUTO` (theo ngưỡng nhiệt độ, ánh sáng) và `MANUAL`.
- Điều khiển trực tiếp trên mạch (OLED + joystick/nút nhấn), qua web dashboard và bằng giọng nói tiếng Việt (`bật đèn`, `tắt đèn`, `bật quạt`, `tắt quạt`).

## Cấu trúc thư mục

- `firmware/classroom_local/`: Mã nguồn ESP32 (Arduino IDE / `arduino-cli`).
- `backend/`: API FastAPI, cầu nối MQTT TLS, nhận dạng giọng nói và lưu dữ liệu (SQLite / PostgreSQL).
- `frontend/`: Giao diện web React + Vite.

## Cài đặt nhanh

1. **ESP32**: Sao chép `firmware/classroom_local/secrets.example.h` thành `secrets.h`, điền Wi-Fi / MQTT / Voice token rồi nạp `classroom_local.ino` (`ESP32 Dev Module`, `Huge APP`).
2. **Backend**: Sao chép `backend/.env.example` thành `backend/.env`, cài `backend/requirements.txt` và chạy `uvicorn app.main:app --reload`.
3. **Frontend**: Vào thư mục `frontend/`, chạy `pnpm install` rồi `pnpm dev`.
4. **Deploy**: Dùng `Dockerfile` ở thư mục gốc để triển khai lên Render (hoặc chạy `python package_cloud.py` nếu dùng repo deploy riêng).
