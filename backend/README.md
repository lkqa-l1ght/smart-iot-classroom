# Backend phòng học IoT

FastAPI nhận `telemetry`, `status` và `state` từ ESP32 qua MQTT. SQLAlchemy lưu số đo và trạng thái vào SQLite. REST cung cấp dữ liệu ban đầu và lịch sử. WebSocket chuyển tiếp bản cập nhật sau khi dữ liệu đã được lưu.

Backend cũng gửi lệnh đèn trắng và quạt qua MQTT. Xem [hướng dẫn giao diện web](../frontend/README.md) để điều khiển trong chế độ MANUAL.

Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL. API trả `state.yellow_status` tương ứng là `on` hoặc `off`.

## Chạy trên Windows

1. Lấy địa chỉ broker EMQX Cloud và tài khoản MQTT của backend. ESP32 dùng tài khoản riêng và kết nối cùng broker. [Hướng dẫn cấu hình EMQX và ESP32](../docs/emqx-render.md)
2. Mở PowerShell ở thư mục gốc của repository. Cài thư viện vào môi trường Python 3.12 và tạo tệp cấu hình backend bằng [`uv`](https://docs.astral.sh/uv/getting-started/installation/).

   ```powershell
   Set-Location .\backend
   if (-not (Test-Path -LiteralPath '.\.venv\Scripts\python.exe')) { uv venv --python 3.12 }
   uv pip install --python '.\.venv\Scripts\python.exe' -r requirements.txt
   if (-not (Test-Path -LiteralPath '.env')) { Copy-Item '.env.example' '.env' }
   ```

3. Điền địa chỉ broker vào `MQTT_HOST` và mật khẩu tài khoản backend vào `MQTT_PASSWORD` trong `.env`. Giữ `MQTT_PORT=8883` và `MQTT_TLS=true`. Dùng dấu nháy quanh giá trị mật khẩu nếu có khoảng trắng hoặc ký tự `#`. Khởi động Uvicorn.

   ```powershell
   .\.venv\Scripts\python.exe -m uvicorn app.main:app --host 127.0.0.1 --port 8000
   ```

4. Mở [Swagger UI](http://127.0.0.1:8000/docs) hoặc gọi API bằng PowerShell.

   ```powershell
   Invoke-RestMethod 'http://127.0.0.1:8000/api/health'
   Invoke-RestMethod 'http://127.0.0.1:8000/api/devices/status'
   Invoke-RestMethod 'http://127.0.0.1:8000/api/sensors/latest'
   Invoke-RestMethod 'http://127.0.0.1:8000/api/sensors/history?limit=20'
   ```

`mqtt_configured: false` báo thiếu thông tin đăng nhập MQTT. Nếu `mqtt_configured: true` và `mqtt_connected: false`, kiểm tra broker, host, cổng và tài khoản backend. Nếu MQTT đã kết nối nhưng ESP32 còn offline, kiểm tra Serial Monitor và thông tin trong `secrets.h`. Nếu endpoint số đo mới nhất trả HTTP 404, đợi ESP32 gửi một mẫu hợp lệ và kiểm tra cả AHT20 lẫn TEMT6000.

## API

| Điểm truy cập | Dữ liệu trả về |
| --- | --- |
| `GET /api/health` | Trạng thái API, cấu hình MQTT và kết nối broker. |
| `GET /api/devices` | Danh sách thiết bị đã cấu hình. Bản hiện tại đọc một ESP32. |
| `GET /api/devices/status` | Trạng thái online, phiên MQTT và thời gian nhận heartbeat gần nhất. |
| `GET /api/devices/state` | Ảnh chụp firmware gần nhất của LED trắng, quạt, mode và trạng thái cảm biến. `state_current: true` xác nhận ảnh chụp còn mới và thuộc phiên ESP32 đang kết nối. |
| `POST /api/devices/command` | Nhận `{"actuator":"led","requested_state":true}` cho LED trắng hoặc `"actuator":"fan"` cho quạt. Khi ESP32 xác nhận, HTTP 200 trả `command_id`, `result` và bản tin `state` tương ứng. |
| `GET /api/sensors/latest` | Mẫu được backend nhận gần nhất. |
| `GET /api/sensors/history?start=…&end=…&limit=…` | Mẫu trong khoảng thời gian Unix giây, hai đầu lấy bao gồm. Mặc định lấy 120 mẫu mới nhất trong khoảng rồi trả theo thời gian tăng dần. Giới hạn tối đa 1.000 mẫu. |
| `WS /ws/realtime` | Sự kiện mới theo định dạng `{"type":"telemetry","data":{…}}`. Các loại còn lại là `status`, `state` và `mqtt`. Gọi REST khi mở trang và sau khi WebSocket kết nối lại để lấy dữ liệu đầy đủ. |

Ví dụ phản hồi số đo khi ESP32 chưa đồng bộ giờ.

```json
{
  "device_id": "esp32_01",
  "boot_id": "0123456789abcdef",
  "seq": 12,
  "temperature": 27.5,
  "humidity": 65.2,
  "light": 310.0,
  "timestamp": 1770000000,
  "timestamp_source": "server",
  "received_at": 1770000000.42
}
```

Bảng `devices` dùng `device_id` làm khóa chính. Bảng `sensor_readings` tham chiếu thiết bị qua khóa ngoại, có chỉ mục theo thiết bị và thời gian. Ràng buộc duy nhất `(device_id, boot_id, seq)` loại mẫu nhận lại. Kết nối MQTT chạy trên luồng Paho. Việc ghi SQLite chạy trên luồng riêng của máy chủ ứng dụng. Backend chỉ báo online sau khi nhận heartbeat live và coi thiết bị offline nếu quá 16 giây chưa có heartbeat, nhận thông báo offline của phiên hiện tại hoặc mất kết nối broker.

### Chế độ, ngưỡng và lịch sử

| API | Dữ liệu |
| --- | --- |
| `PUT /api/devices/mode` | `{"mode":"AUTO"}` hoặc `{"mode":"MANUAL"}` |
| `PUT /api/settings/thresholds` | `{"temperature_threshold":28,"light_threshold":200}`. Hai số bắt buộc, lần lượt từ −38 đến 80 °C và từ 0 đến 54512 lux. |
| `GET /api/settings/thresholds` | Ngưỡng đã lưu và phiên bản. Phiên bản 0 là mặc định chưa xác nhận. Đọc chế độ hiện hành từ `/api/devices/state`. |
| `GET /api/devices/commands?limit=20` | Từ 1 đến 100 lệnh mới nhất, gồm cả đồng bộ. Xem `execution_status`, `timestamp` và `confirmed_at` theo giây Unix. |

Chỉ chạy một tiến trình FastAPI cho thiết bị này. Backend dùng khóa trong tiến trình để xếp từng lệnh và lưu cấu hình khi nhận xác nhận đúng phiên bản. Một xác nhận đến muộn có thể cập nhật nhật ký sau khi HTTP đã hết thời gian chờ.

### Xác nhận lệnh điều khiển

- Từ một heartbeat mới, FastAPI lấy `session_id` và thời hạn theo uptime của ESP32. Backend gửi QoS 1 và chờ bản tin `state` có cùng `session_id` và `command_id`. Bản tin PUBACK của broker chỉ xác nhận vận chuyển MQTT.
- Backend kiểm tra phiên chưa đồng bộ mỗi 5 giây và gửi lại ngưỡng đã lưu, giữ chế độ trên ESP32. Khi chưa có cấu hình trong SQLite, dùng `TEMPERATURE_THRESHOLD` và `LIGHT_THRESHOLD` từ môi trường, mặc định 28 °C và 200 lux. Với lệnh thủ công, backend có thể đồng bộ ngay và yêu cầu ESP32 vẫn đang ở MANUAL.
- HTTP 409 báo ESP32 đang AUTO, đang xử lý lệnh hoặc từ chối lệnh. HTTP 503 báo thiếu kết nối hoặc trạng thái mới. HTTP 504 báo quá thời gian chờ phản hồi. Sau lỗi, đọc lại `GET /api/devices/state` để xác định kết quả do ESP32 báo.

Trường `mic_dbfs` trong telemetry, REST và WebSocket chứa mức RMS cao nhất trong chu kỳ, từ −144 đến 0 dBFS. Khi thiếu tín hiệu hoặc dùng firmware cũ, API trả `null`. Backend tự thêm cột REAL vào SQLite hiện có khi khởi động.
