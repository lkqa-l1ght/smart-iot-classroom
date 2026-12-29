# MQTT cho ESP32 phòng học

ESP32 và FastAPI kết nối cùng broker EMQX Cloud qua MQTT TLS cổng `8883`, dùng hai tài khoản riêng. Tác vụ mạng của ESP32 xử lý Wi-Fi và MQTT. Vòng lặp chính đọc cảm biến, cập nhật OLED và điều khiển GPIO. Khi mất kết nối, joystick và OLED vẫn hoạt động. [Hướng dẫn cấu hình](emqx-render.md)

## Topic và dữ liệu

| Topic dưới `classroom/esp32_01/` | Chiều | QoS và retain | Payload |
| --- | --- | --- | --- |
| `telemetry` | ESP32 → backend | QoS 0, không retain | `device_id`, `boot_id`, `seq`, `temperature` (°C), `humidity` (%RH), `light` (lux), `timestamp` (Unix giây hoặc `null`). |
| `status` | ESP32/broker → backend | Heartbeat QoS 0, Will QoS 1, cả hai retained | `device_id`, `session_id`, `online` và `uptime_ms` với heartbeat online. ESP32 phát ngay khi kết nối và mỗi 5 giây. |
| `state` | ESP32 → backend | QoS 0, không retain | `device_id`, `session_id`, `state_seq`, `led`, `fan`, `mode`, `settings_version`, `settings_synced`, `climate_ok`, `light_ok`, `yellow_status`. Kèm `command_id` và `result` sau phản hồi lệnh. |
| `command` | Backend → ESP32 | QoS 1, không retain | `type`, `command_id`, `session_id`, `expires_uptime_ms` và các trường theo loại lệnh. |

ESP32 chỉ gửi telemetry nếu cả hai cảm biến hợp lệ. Trường `light` là độ rọi ước tính bằng lux từ TEMT6000. `timestamp: null` yêu cầu backend dùng thời gian nhận và ghi nguồn thời gian. `boot_id` và `seq` giúp phát hiện mẫu lặp. Trong lúc mất mạng, firmware bỏ mẫu MQTT và tiếp tục cập nhật số đo tại chỗ.

`yellow_status` nhận `on` trong AUTO và `off` trong MANUAL.

### Gửi lệnh và đọc xác nhận

- Lấy `session_id` và `uptime_ms` từ một heartbeat live vừa nhận. Đặt `expires_uptime_ms = uptime_ms + 8000` và gửi trước khi hết hạn. Đồng hồ này chạy từ lúc ESP32 khởi động và không phụ thuộc vào NTP. ESP32 đổi ID phiên sau mỗi lần kết nối MQTT.
- `command_id` dài 1–36 ký tự ASCII, gồm chữ, số, `_` hoặc `-`. Dùng ID mới cho mỗi yêu cầu mới. Nếu thử gửi lại một yêu cầu chưa rõ kết quả, giữ nguyên cả ID và payload.
- `apply_settings` gửi `settings_version` là số nguyên dương tăng dần, `mode` là `MANUAL` hoặc `AUTO`, `temperature_threshold` trong `[-38, 80]` °C và `light_threshold` trong `[0, 54512]` lux. ESP32 dùng biên tắt cách ngưỡng bật 2°C cho quạt và 100 lux cho đèn. Sau reconnect, gửi lại bản cấu hình đầy đủ cho phiên mới. Local AUTO có thể dùng ngưỡng dự phòng trước khi có cấu hình MQTT. Thao tác local đổi mode được phản ánh trong `state`, phiên bản cấu hình vẫn do backend quản lý.
- Backend gửi `only_if_manual: true` khi đồng bộ cho lệnh bật/tắt từ web. Firmware trả `auto_mode` nếu ESP32 đã chuyển sang AUTO tại chỗ trong lúc đồng bộ.
- Với `preserve_mode: true`, ESP32 giữ chế độ hiện tại khi áp dụng ngưỡng. Đổi chế độ từ web gửi `preserve_mode: false`. Backend kiểm tra mỗi 5 giây và gửi ngưỡng đã lưu nếu phiên mới chưa đồng bộ.
- `set_actuator` gửi `actuator` là `led` hoặc `fan`, cùng `requested_state` kiểu boolean. ESP32 chỉ chấp nhận lệnh này khi phiên đã đồng bộ cấu hình và mode thực tế là `MANUAL`.
- Xác nhận ở `state` bằng `session_id` và `command_id`. `result: applied` xác nhận firmware đã áp dụng yêu cầu. Các mã khác gồm `expired`, `invalid`, `settings_required`, `stale_settings`, `auto_mode`, `busy`. Lệnh sai phiên bị bỏ qua. Gửi tuần tự theo thiết bị và chờ xác nhận trước khi gửi yêu cầu mới để lần lặp snapshot định kỳ còn chứa phản hồi cần tìm.

Trường `mic_dbfs` trong telemetry, REST và WebSocket chứa mức RMS cao nhất trong chu kỳ, từ −144 đến 0 dBFS. Khi thiếu tín hiệu hoặc dùng firmware cũ, API trả `null`. Backend tự thêm cột REAL vào SQLite hiện có khi khởi động.
