# Vận hành dashboard Render với ESP32

Chuẩn bị ESP32 đã đấu theo [bảng chân](hardware.md), cáp USB truyền dữ liệu, nguồn quạt 5 V và Wi-Fi 2,4 GHz có Internet. Ngắt nguồn trước khi sửa dây. Cấp nguồn riêng cho quạt và nối GND nguồn quạt với GND ESP32.

Xem [sơ đồ đấu dây và bài thử mic I²S](mic.md) trước khi cấp nguồn.

## 1. Cấu hình một lần

1. Lấy địa chỉ broker EMQX Cloud và tạo hai tài khoản MQTT, một cho ESP32 và một cho backend. [Cấu hình EMQX Cloud](emqx-render.md#1-tạo-broker-emqx-cloud-serverless)
2. Cấu hình Wi-Fi và tài khoản MQTT của ESP32 trong `secrets.h`, nạp firmware và mở Serial Monitor ở 115200 baud. [Cấu hình ESP32](emqx-render.md#2-cấu-hình-và-nạp-esp32)
3. Cấu hình tài khoản MQTT của backend trong dịch vụ Render. Chờ dịch vụ chuyển sang **Live**. [Triển khai Render](emqx-render.md#3-đưa-web-lên-github-và-render)

## 2. Xác nhận kết nối

Trên Serial Monitor, chờ dòng `Wi-Fi connected` rồi `MQTT connected`. Mở dashboard trên Render và đăng nhập bằng `admin` với mật khẩu `WEB_PASSWORD`. Dashboard hiển thị số đo sau khi nhận mẫu hợp lệ đầu tiên.

## 3. Vào web để điều khiển

Mở URL HTTPS của Render trên điện thoại hoặc máy tính.

1. Chờ nhãn **ESP32 trực tuyến**, có nhiệt độ/độ ẩm/ánh sáng và thời điểm cập nhật mới. Mỗi mẫu firmware cách nhau khoảng 5 giây.
2. Trong **Cấu hình tự động**, bấm **MANUAL** và chờ xác nhận.
3. Bấm **Bật/Tắt** trên thẻ **Đèn trắng** hoặc **Quạt**, chờ ESP32 xác nhận rồi quan sát thiết bị thật. Không bấm liên tiếp khi đang chờ.
4. Muốn tự động: điền cả hai ngưỡng, bấm **Lưu ngưỡng**, chờ xác nhận rồi bấm **AUTO**. Lúc này hai nút thiết bị bị khóa. Muốn bật/tắt tay, chuyển lại MANUAL.
5. Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL.

Để chẩn đoán, mở `/api/health`, `/api/devices/state` và `/api/sensors/latest` trên cùng địa chỉ Render sau khi đăng nhập. Kết nối bình thường có `mqtt_configured: true`, `mqtt_connected: true`, `online: true` và `state_current: true`. Số đo mới nhất trả 404 trước khi có mẫu hợp lệ.

## 4. Ý nghĩa đèn vàng GPIO33

Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL. Lỗi cảm biến vẫn hiển thị trên web. Trong AUTO, quạt mặc định bật trên 28 °C và tắt dưới 26 °C. Từ 26 đến 28 °C giữ trạng thái trước đó.

## 5. Bảng thử trên bàn

Ghi kết quả thật vào từng hàng; các kết quả dưới đây là điều kiện mong đợi.

| Bài thử | Thao tác | Điều kiện đạt |
| --- | --- | --- |
| Khởi động | Cấp nguồn, mở Serial, chờ hai chu kỳ | OLED và số đo Serial có dữ liệu; ESP32 về MANUAL, quạt/đèn trắng tắt. |
| Ánh sáng | Che rồi bỏ che TEMT6000 | mV/lux thay đổi đúng chiều; số đo web cập nhật sau chu kỳ đọc. |
| Tại chỗ | Menu OLED: bật/tắt WHITE LED và FAN trong MANUAL | Vật thật và web khớp. Mục YELLOW LED chỉ xem trạng thái. |
| Điều khiển web | Bật/tắt lần lượt đèn trắng và quạt | Có xác nhận trên web; vật thật và OLED khớp; không reset khi quạt chạy. |
| Cảnh báo nóng riêng | Chọn MANUAL. Với nhiệt độ T hiện tại, đặt ngưỡng nhiệt T−1; đặt ngưỡng sáng 0 và bảo đảm độ sáng trên 100 lux | Đèn vàng tắt, quạt vẫn theo thao tác tay. Tăng ngưỡng nhiệt lên T+3 để xóa cảnh báo. |
| Cảnh báo thiếu sáng riêng | Giữ ngưỡng nhiệt T+3; với ánh sáng L, đặt ngưỡng sáng L+50 | Đèn vàng tắt ở MANUAL. Web báo thiếu sáng. |
| AUTO | Đặt ngưỡng nhiệt T−1, sáng L+50, rồi chọn AUTO | Quạt/đèn trắng bật theo số đo; đèn vàng sáng; nút thủ công trên web bị khóa. |
| Biên hồi phục | Tăng ngưỡng nhiệt lên T+3; tăng độ sáng qua ngưỡng sáng+100 | Quạt và đèn trắng tắt theo từng biên; đèn vàng vẫn sáng cho tới khi chuyển sang MANUAL. |
| Lỗi AHT20 | Tắt nguồn trước khi tháo nhánh AHT20, giữ OLED trên bus, rồi cấp lại | Sau lần đọc đầu: OLED hiện --, đèn vàng tắt ở MANUAL, web báo lỗi AHT20. Lắp lại khi đã ngắt nguồn và thử lại. |
| Mất kết nối | Ngắt Wi-Fi của ESP32 trong khi board vẫn được cấp nguồn | Web báo ESP32 ngoại tuyến và khóa điều khiển. OLED và chế độ tại chỗ tiếp tục hoạt động. |
| Phục hồi | Bật lại Wi-Fi, chờ ESP32 kết nối | Phiên MQTT mới, dữ liệu trở lại, ngưỡng được đồng bộ và mode tại chỗ được giữ. |
| Chạy bền | Chạy 30 phút, bật/tắt quạt nhiều lần | Không reset bất thường; ghi số mẫu thiếu, lỗi cảm biến và lần mất kết nối. |

Các giá trị thử phải nằm trong miền cho phép của form (−38…80 °C, 0…54512 lux). Nếu ánh sáng L quá thấp để đặt L−101, dùng nguồn sáng để vượt biên hồi phục. Ghi lại và khôi phục ngưỡng ban đầu, chọn MANUAL rồi tắt quạt/đèn trắng sau khi thử. Không dùng nguồn nhiệt mạnh trực tiếp lên cảm biến.

## 6. Đo và xử lý lỗi

Thực hiện 20 lệnh bật/tắt trong MANUAL và ghi số lần thiết bị thật phản hồi đúng. Đọc nhật ký lệnh ở `/api/devices/commands?limit=20` trên địa chỉ Render.

Với lệnh `applied`, hiệu `confirmed_at` trừ `timestamp` là thời gian backend chờ xác nhận, tính theo giây. Ghi riêng các quan sát trên mạch, kèm ngày, nguồn, mạng và ảnh hoặc log.

| Hiện tượng | Kiểm tra |
| --- | --- |
| Không mở được dashboard | Kiểm tra URL HTTPS, trạng thái và nhật ký triển khai trên Render. |
| API không trả lời | Mở `/healthz` trên địa chỉ Render và xem nhật ký của dịch vụ. |
| `mqtt_configured: false` | Kiểm tra `MQTT_HOST`, `MQTT_USERNAME` và `MQTT_PASSWORD` trong cấu hình backend. |
| `mqtt_connected: false` | Kiểm tra địa chỉ EMQX Cloud, tài khoản MQTT của backend và trạng thái broker. |
| ESP32 offline | Kiểm tra Serial, Wi-Fi 2,4 GHz, địa chỉ EMQX Cloud, cổng 8883 và tài khoản MQTT của ESP32 trong `secrets.h`. |
| Có kết nối nhưng thiếu số đo | Cả AHT20 và TEMT6000 phải hợp lệ mới phát telemetry; xem cờ `climate_ok`/`light_ok` và Serial. |
| Nút web bị khóa | Chờ trạng thái mới; chuyển MANUAL nếu điều khiển tay; đợi lệnh trước hoàn tất. |
| Đèn vàng bật/tắt ngược mô tả | Đối chiếu mức kích của module; chỉnh `kYellowLedActiveLow` rồi nạp lại. |
| Web yêu cầu firmware mới | Nạp sketch đã có `yellow_status`; firmware cũ vẫn điều khiển quạt/đèn trắng được. |
| Hết thời gian chờ lệnh | Đọc lại trạng thái và quan sát mạch trước khi gửi lại vì lệnh có thể đã thực hiện. |
