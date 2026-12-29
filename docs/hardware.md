# Phần cứng hệ thống phòng học thông minh

## Danh sách linh kiện

| Linh kiện | Số lượng | Vai trò hoặc yêu cầu |
| --- | ---: | --- |
| Board phát triển ESP32-WROOM-32 loại 30 chân | 1 | Đọc cảm biến, điều khiển đầu ra và kết nối Wi-Fi. |
| Expansion board cho ESP32 | 1 | Phải khớp sơ đồ chân và khoảng cách giữa hai hàng chân của board ESP32 30 chân. |
| Module joystick | 1 | Di chuyển giữa các mục trên giao diện tại chỗ. |
| Nút nhấn rời | 1 | Xác nhận lựa chọn hoặc thực hiện thao tác tại chỗ. |
| Màn hình | 1 | Hiển thị số đo, trạng thái thiết bị và menu điều khiển tại chỗ. |
| Module TEMT6000 | 1 | Đo ánh sáng môi trường bằng tín hiệu analog. |
| Keyestudio L9110 Fan Motor Module | 1 | Quạt DC 5 V với driver tích hợp. |
| Keyestudio White LED Module | 1 | Mô phỏng đèn phòng. |
| Keyestudio Yellow LED Module | 1 | Báo AUTO. |
| Module AHT20 | 1 | Đo nhiệt độ và độ ẩm không khí qua I²C. |
| Mic I²S tương thích INMP441 | 1 | Đo mức âm dBFS. [Đấu dây và thử mic](mic.md) |

## Bảng đấu dây trên expansion board ESP32 30 chân

Gắn ESP32 vào expansion board đúng chiều theo vị trí USB và nhãn chân. Bảng dùng tên chân in trên board, ví dụ `D21` tương ứng GPIO21; GPIO36 có thể ghi `VP` hoặc `SVP`. Nếu cổng mở rộng có ba hàng `S/V/G`, dùng `S` cho tín hiệu GPIO, `G` cho GND và chỉ lấy nguồn từ `V` sau khi xác nhận hàng đó đang ở **3,3 V**. Nếu hàng `V` là 5 V, lấy nguồn cho các module logic từ chân riêng `3V3`.

| Thiết bị | Chân module hoặc linh kiện | Chân trên expansion board |
| --- | --- | --- |
| OLED SH1106 I²C 128×64 | `SDA`, `SCL`, `VCC`, `GND` | `D21`, `D22`, `3V3`, `GND`. Firmware thử lần lượt `0x3C` và `0x3D`. |
| AHT20 | `SDA`, `SCL`, `VCC`/`VIN`, `GND` | `D21`, `D22`, `3V3`, `GND`. Địa chỉ I²C `0x38`. |
| TEMT6000 | `SIG`/`OUT`/`AO`, `VCC`/`+`, `GND`/`−` | `VP` (GPIO36, ADC1), `3V3`, `GND`. |
| Mic I²S INMP441 | `SCK`, `WS`, `SD`, `L/R`, `VDD`, `GND` | `D14`, `D27`, `VN` (GPIO39), `GND`, `3V3`, `GND`. |
| Joystick analog | `VRx`/`HORZ`, `VRy`/`VERT`, `VCC`, `GND` | `D34`, `D35`, `3V3`, `GND`. Chân `SW` để trống khi dùng nút nhấn rời. |
| Nút nhấn rời | Hai tiếp điểm | Một đầu → `D32`, một đầu → `GND`. Firmware dùng `INPUT_PULLUP`, nhấn đọc mức LOW. |
| Keyestudio LED trắng | `S`, `V`/`+`, `G`/`−` | `S` của `D25`, `3V3`, `G` của `D25`. |
| Keyestudio LED vàng | `S`, `V`/`+`, `G`/`−` | `S` của `D33`, `3V3`, `G` của `D33`. |
| Keyestudio quạt L9110 | `INA`, `INB`, `VCC`, `GND` | `S` của `D26`, `GND` chung, `+5 V` từ nguồn quạt, `GND` chung. |

**OLED và AHT20 nối song song** trên cùng bus I²C. Chia `D21` tới cả hai chân SDA, `D22` tới cả hai chân SCL. Kiểm tra module OLED hỗ trợ cấp 3,3 V và xác nhận điện trở kéo SDA/SCL lên 3,3 V. Serial Monitor in địa chỉ OLED mà firmware khởi tạo. [Sơ đồ chân AHT20](https://learn.adafruit.com/adafruit-aht20/pinouts)

**TEMT6000 xuất điện áp analog.** Cấp module từ 3,3 V để giữ tín hiệu trong miền của ESP32. GPIO34, GPIO35 và GPIO36 đều thuộc ADC1, phù hợp để đọc hai trục joystick và ánh sáng trong lúc ESP32 dùng Wi‑Fi. Việc hiển thị lux tuyệt đối cần hiệu chuẩn theo module và điều kiện đo. [Hướng dẫn TEMT6000 của SparkFun](https://learn.sparkfun.com/tutorials/temt6000-ambient-light-sensor-hookup-guide/all) · [Bảng chân ESP32 của Espressif](https://github.com/espressif/esp-idf/blob/master/docs/en/api-reference/peripherals/gpio/esp32.inc)

## Nguồn cho LED và quạt L9110

Hai module LED dùng `3V3` từ ESP32. Có thể cắm `V` của từng module vào hàng `V` của cụm `D25` hoặc `D33` nếu đo được hàng đó ở 3,3 V. Đấu theo chữ in trên từng mạch. Firmware mặc định xuất `HIGH` khi bật LED. Nếu LED vàng hoạt động ngược, đặt `kYellowLedActiveLow` thành `true` trong `classroom_local.ino`. Ví dụ của Keyestudio cho KS0016 và KS0234 ghi `LOW` là mức bật. [LED trắng KS0016](https://docs.keyestudio.com/projects/KS0016/en/latest/docs/KS0016.html) · [LED vàng KS0234](https://docs.keyestudio.com/projects/KS0234/en/latest/docs/KS0234.html)

ESP32 dùng nguồn USB. Quạt dùng nguồn **5 V riêng**. Nối cực âm nguồn quạt với một chân `G` trên expansion board để tạo GND chung cho hai mạch. Giữ `INB` ở GND để dùng một chiều quay. Firmware đưa `D26` lên `HIGH` để chạy quạt và kéo xuống `LOW` để dừng. [Quạt Keyestudio KS0168](https://docs.keyestudio.com/projects/KS0168/en/latest/docs/KS0168.html)

```text
S của D26 ───────────────── INA
+5 V nguồn quạt ─────────── VCC
G của ESP32 ─┬───────────── INB
             ├───────────── GND của module quạt
             └───────────── Cực âm nguồn 5 V
```

## Thao tác và trạng thái firmware

VRx (D34) chuyển màn hình khi gạt trái hoặc phải. Từ màn hình số đo, gạt ngang để mở menu. Gạt ngang lần nữa để trở về. VRy (D35) đọc mức thấp khi gạt lên và mức cao khi gạt xuống. Trong menu, gạt xuống từ MODE đến WHITE LED rồi gạt lên để về MODE. Thả joystick về giữa sau mỗi lần gạt. Nút rời mở menu hoặc xác nhận lựa chọn.

Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL. Mục YELLOW LED chỉ hiển thị trạng thái.

Firmware đọc AHT20 tại `0x38` và TEMT6000 tại `VP` mỗi 5 giây. Màn hình chính chia đôi bằng nét đứt và căn giữa kết quả của từng ô. Nhiệt độ và độ ẩm được làm tròn đến số nguyên, với ký hiệu `°C` và `%` nhỏ ở góc trên bên phải. Nhãn, menu và dòng trạng thái LED/quạt dùng chữ pixel 4×5. AHT20 lỗi hoặc chưa có mẫu hợp lệ thì hai ô hiện `--`.

Nạp `firmware/classroom_local/classroom_local.ino` và mở Serial Monitor ở **115200 baud**. Sau khoảng 5 giây, kiểm tra dòng `AHT20` và `TEMT6000`. Che TEMT6000 rồi bỏ che để kiểm tra điện áp `mV` và giá trị ánh sáng thay đổi. Mạch analog có thể đọc `0 mV` khi tối, nên cần thử thay đổi ánh sáng để xác nhận kết nối.

Phép đổi sang lux giả định module TEMT6000 có điện trở tải **10 kΩ** và dùng độ nhạy điển hình **0,5 µA/lx**. Nếu điện trở trên module khác, sửa `kTemt6000ResistorOhms`. Giá trị lux cần hiệu chuẩn bằng máy đo tham chiếu nếu dùng để so sánh định lượng. [Đặc tính TEMT6000 của Vishay](https://www.vishay.com/docs/81579/temt6000.pdf) · [ADC Arduino-ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/adc.html)

## Kiểm tra trên mạch thật trước khi demo

Firmware đã biên dịch với Arduino ESP32 core 3.3.12 và board `esp32:esp32:esp32`. Dùng các bước dưới đây để xác nhận kết quả trên bộ linh kiện đã lắp. Xem [đấu dây và thử mic I²S](mic.md).

| Hạng mục | Thao tác | Kết quả mong đợi |
| --- | --- | --- |
| Nguồn và OLED | Cấp USB cho ESP32, cấp 5 V riêng cho L9110 và nối GND chung. Khởi động với Serial Monitor ở 115200 baud. | OLED sáng và Serial in địa chỉ `0x3C` hoặc `0x3D`. Khi quạt chạy, OLED ổn định và ESP32 không khởi động lại. |
| AHT20 | Quan sát hai chu kỳ đọc trên Serial và OLED. | Serial có nhiệt độ và độ ẩm khoảng mỗi 5 giây. OLED hiển thị hai giá trị nguyên. |
| TEMT6000 | Che cảm biến, sau đó bỏ che. | Giá trị mV và lux ước tính trên Serial tăng khi nhận thêm ánh sáng. |
| Điều khiển tại chỗ | Mở menu, chọn `MANUAL`, bật/tắt `WHITE LED` và `FAN`; xem `YELLOW LED`. | Đèn trắng/quạt khớp OLED. Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL. |
| Wi-Fi và MQTT | Nạp firmware đã cấu hình EMQX Cloud trong `secrets.h`. Mở Serial và dashboard Render. | ESP32 kết nối broker, phát heartbeat khoảng mỗi 5 giây và gửi số đo khi cả hai cảm biến hợp lệ. Khi ngắt kết nối MQTT, các chức năng tại chỗ vẫn hoạt động. |

Xem [hướng dẫn kết nối EMQX Cloud và Render](emqx-render.md).
