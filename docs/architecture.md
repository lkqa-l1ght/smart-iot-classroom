# Kiến trúc phòng học thông minh

ESP32 gửi số đo đến EMQX Cloud qua MQTT TLS. FastAPI trên Render nhận dữ liệu, phục vụ dashboard React qua HTTPS và gửi lệnh về ESP32 qua cùng broker. [Hướng dẫn triển khai](emqx-render.md)

## Sơ đồ hệ thống

```mermaid
flowchart LR
    subgraph Room["Cụm phần cứng"]
        direction TB
        Sensors["AHT20 · TEMT6000 · Mic I²S"] -->|Số đo| ESP["ESP32-WROOM-32"]
        Input["Joystick · Nút nhấn"] -->|Thao tác tại chỗ| ESP
        ESP -->|Hiển thị và điều khiển| Output["OLED SH1106 · LED trắng<br/>LED vàng · Quạt L9110"]
    end

    Broker["EMQX Cloud · MQTT TLS 8883"]

    subgraph Render["Render"]
        direction TB
        API["FastAPI · API và dashboard React"]
    end

    DB[("SQLite hoặc PostgreSQL")]
    Browser["Trình duyệt · máy tính hoặc điện thoại"]
    ESP <-->|Số đo, trạng thái và lệnh| Broker
    Broker <-->|Bản tin MQTT| API
    API <-->|Lưu và truy vấn| DB
    Browser <-->|HTTPS · REST và WebSocket| API
```

- **Giám sát.** ESP32 đọc AHT20 và TEMT6000 mỗi 5 giây. Khi cả hai cảm biến hợp lệ, ESP32 gửi số đo qua `telemetry`. Backend kiểm tra dữ liệu, loại mẫu trùng và lưu vào cơ sở dữ liệu đã cấu hình. Dashboard hiển thị số đo mới nhất qua REST và WebSocket, cùng biểu đồ lịch sử theo khoảng 15, 30 hoặc 60 phút.
- **Điều khiển.** Web gửi lệnh bật/tắt LED trắng hoặc quạt đến FastAPI. Backend phát `command` qua EMQX Cloud. ESP32 xử lý trong `MANUAL` và gửi lại `state` với `command_id`. Giao diện hiển thị trạng thái từ bản tin ESP32.
- **Điều khiển tại chỗ.** Joystick và nút nhấn dùng menu OLED. Trong `AUTO`, ESP32 dùng nhiệt độ để điều khiển quạt và ánh sáng để điều khiển LED trắng. Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL.

[Sơ đồ chân và cấp nguồn](hardware.md) · [Topic MQTT và dữ liệu](mqtt-protocol.md)

## Cấu trúc thư mục

```text
pj_IoT/
├── firmware/
│   └── classroom_local/          Sketch chính chạy trên ESP32
│   │   ├── classroom_local.ino   GPIO, cảm biến, joystick, MANUAL/AUTO
│   │   ├── aht20_sensor.*        Đọc AHT20 qua I²C
│   │   ├── display_ui.*          Bố cục màn hình SH1106 và menu
│   │   ├── display_assets.h      Font pixel, ký hiệu và bitmap
│   │   ├── classroom_mqtt.*      Wi-Fi, MQTT, telemetry và xác nhận lệnh
│   │   └── secrets.example.h    Mẫu cấu hình Wi-Fi và MQTT của ESP32
├── backend/
│   ├── app/
│   │   ├── main.py              REST API và WebSocket
│   │   ├── mqtt_bridge.py       Nhận/phát MQTT, khớp phản hồi của ESP32
│   │   ├── control.py           Lệnh thiết bị, chế độ và đồng bộ ngưỡng
│   │   ├── database.py          Các bảng SQLite và truy vấn lịch sử
│   │   ├── schemas.py           Kiểm tra bản tin MQTT và yêu cầu API
│   │   └── config.py            Đọc cấu hình từ môi trường
│   ├── .env.example            Mẫu cấu hình backend
│   └── README.md               Hướng dẫn chạy và danh sách API
├── frontend/
│   ├── src/main.tsx             Trang React và điều khiển thiết bị
│   ├── src/Automation.tsx      Đổi chế độ và chỉnh ngưỡng
│   ├── src/SensorDashboard.tsx  Thẻ số đo và bộ lọc lịch sử
│   ├── src/SensorHistoryChart.tsx Biểu đồ nhiệt độ, độ ẩm và ánh sáng
│   ├── src/sensors.ts           Đọc REST và đồng bộ mẫu từ WebSocket
│   ├── src/styles.css           Giao diện và bố cục responsive
│   ├── vite.config.ts           Chuyển tiếp REST và WebSocket đến FastAPI
│   └── README.md               Hướng dẫn mở trang điều khiển
├── docs/
│   ├── architecture.md          Sơ đồ cấu trúc và lộ trình
│   ├── hardware.md              Danh sách linh kiện, đấu dây, kiểm tra mạch
│   └── mqtt-protocol.md         Cấu hình broker, topic và định dạng bản tin
└── Dockerfile                  Build ứng dụng web cho Render
```

Các tên có `.*` chỉ cặp tệp `.h` và `.cpp`. Tạo `firmware/classroom_local/secrets.h` từ mẫu cho ESP32. Trên Render, cấu hình backend trong **Environment Variables**. Khi phát triển trên máy tính, sao chép `backend/.env.example` thành `backend/.env` để cấu hình kết nối EMQX Cloud.

## Các phần và tiến độ

| Phần | Đã làm | Kết quả xác nhận |
| --- | --- | --- |
| Phần cứng | Danh sách linh kiện, sơ đồ chân và nguồn cho cảm biến, OLED, joystick, nút, LED và quạt. | Đã đối chiếu sơ đồ với firmware. Cần xác nhận hoạt động trên mạch đã lắp. |
| Firmware ESP32 | Đọc nhiệt độ, độ ẩm và ánh sáng. Hiển thị OLED, điều khiển tại chỗ và chạy `MANUAL/AUTO`. | Sketch đã biên dịch cho ESP32. Cần thử số đo, nguồn khi quạt chạy và mức bật của LED thật. |
| Wi-Fi và MQTT | Broker có xác thực, topic gửi số đo/trạng thái và nhận lệnh. Firmware gửi heartbeat và có cơ chế kết nối lại. | Đã kiểm thử giao thức với broker và thiết bị thử nghiệm bằng phần mềm. Cần đo trên mạng Wi-Fi dùng cho demo. |
| Backend và SQLite | Lưu dữ liệu, cung cấp API hiện tại/lịch sử và WebSocket, gửi lệnh và chờ ESP32 xác nhận. | Đã chạy bài kiểm thử dữ liệu sai, mẫu trùng và phản hồi điều khiển đúng ID. |
| Dashboard | Hiển thị bốn số đo, vẽ biểu đồ lịch sử và lọc theo khoảng thời gian. Cảnh báo, đổi chế độ, lưu ngưỡng và bật/tắt LED trắng và quạt theo xác nhận ESP32. | Đã thử qua trình duyệt với dữ liệu MQTT thử nghiệm. Cần kiểm tra lại số đo và lệnh với ESP32 thực tế. |
| [Mic I²S](mic.md) | ESP32 đo dBFS, web hiển thị và lưu lịch sử qua backend. | Đã thử dữ liệu mô phỏng, cần thử mic thật. |

Dashboard giới hạn thời gian chờ khi đọc trạng thái, đọc ngưỡng và gửi lệnh. Khi mất API, giao diện khóa điều khiển cho đến khi kết nối phục hồi. [Hướng dẫn dashboard](../frontend/README.md)

## Thứ tự làm tiếp

```mermaid
flowchart LR
    Bench["Kiểm tra mạch<br/>và OLED"] --> Network["Kết nối ESP32<br/>với EMQX Cloud"]
    Network --> Integration["Thử web ↔ ESP32<br/>trên mạch thật"]
    Integration --> Dashboard["Xác nhận cảnh báo<br/>và ngưỡng trên mạch"]
    Dashboard --> Demo["Chạy demo<br/>và ghi kết quả"]
```

1. **Xác nhận mạch tại bàn.** Nạp sketch mới. Kiểm tra AHT20 và TEMT6000 bằng Serial Monitor, sau đó thử OLED, joystick, nút, hai LED và quạt. Đối chiếu trạng thái hiển thị với từng thiết bị. [Kiểm tra trên mạch thật](hardware.md#kiểm-tra-trên-mạch-thật-trước-khi-demo)
2. **Kết nối ESP32 với EMQX Cloud.** Điền Wi-Fi và địa chỉ EMQX Cloud vào `secrets.h`, rồi kiểm tra dashboard Render nhận được số đo. [Triển khai EMQX Cloud và Render](emqx-render.md)
3. **Thử điều khiển hai chiều.** Chạy trang React, chọn `MANUAL` trên OLED và bật/tắt đèn trắng cùng quạt. Kiểm tra trạng thái web, OLED và phần cứng khớp nhau. Thử thao tác tại chỗ, chuyển `AUTO`, ngắt Wi-Fi rồi kết nối lại. [Web điều khiển](../frontend/README.md)
4. **Thử ngưỡng.** Chỉnh hai ngưỡng trên web, xác nhận AUTO và thử kết nối lại. [Các bước chạy trên mạch thật](real-hardware-guide.md#5-bảng-thử-trên-bàn)
