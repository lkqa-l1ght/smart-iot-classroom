# Dashboard phòng học

Dashboard hiển thị nhiệt độ (°C), độ ẩm (%), ánh sáng (lux ước tính) và âm thanh (dBFS). Các thẻ lấy mẫu mới nhất từ REST và cập nhật theo WebSocket. Biểu đồ dùng lịch sử SQLite qua API. Chọn đại lượng và khoảng 15, 30 hoặc 60 phút để xem. Trang tự truy vấn lại dữ liệu sau khi WebSocket kết nối lại và dùng REST định kỳ khi mất WebSocket.

Trong khu vực điều khiển, trang web bật/tắt LED trắng ở GPIO25 và quạt ở GPIO26. Chọn `MANUAL` trên web hoặc trong menu OLED trên ESP32 để thao tác. Trang web hiển thị trạng thái do firmware báo qua MQTT, kể cả khi thiết bị được điều khiển tại chỗ.

## Chạy trên Windows

1. Chạy FastAPI theo [hướng dẫn backend](../backend/README.md). FastAPI lắng nghe ở `127.0.0.1:8000` và kết nối EMQX Cloud qua TLS.
2. Nạp ESP32 với thông tin Wi-Fi và EMQX Cloud trong `secrets.h`. Chờ ESP32 trực tuyến. [Hướng dẫn nạp ESP32](../docs/emqx-render.md#2-cấu-hình-và-nạp-esp32)
3. Mở PowerShell ở thư mục gốc của repository với Node.js 24 và pnpm 11.

   ```powershell
   Set-Location .\frontend
   pnpm install --frozen-lockfile
   pnpm dev
   ```

4. Mở [dashboard](http://127.0.0.1:5173). Chờ số đo đầu tiên rồi chọn đại lượng và khoảng thời gian để xem biểu đồ. Nếu ESP32 chưa đồng bộ NTP, giờ đo hiển thị theo giờ nhận của backend và có nhãn **Giờ máy chủ**. Khi ESP32 ngoại tuyến hoặc quá 20 giây chưa có mẫu mới, thẻ số đo hiển thị **Lần cuối**.
5. Bấm **Bật** hoặc **Tắt** trên thẻ thiết bị. Trong lúc chờ xác nhận, nút hiển thị **Đang chờ ESP32…**. Khi ESP32 mất kết nối, trang đánh dấu trạng thái đã nhận là **Lần cuối** và khóa nút điều khiển.
6. Trong **Cấu hình tự động**, chọn AUTO để ESP32 điều khiển, MANUAL để bật tắt bằng tay. Lưu cả hai ngưỡng và chờ xác nhận. Ngưỡng áp dụng cả sau khi kết nối lại. ESP32 khởi động lại ở MANUAL.
7. Cảnh báo nhiệt độ cao và thiếu sáng dựa trên số đo mới và phiên bản ngưỡng đã đồng bộ. Đèn vàng sáng khi ở AUTO và tắt khi ở MANUAL.

Xem [hướng dẫn thử trên mạch thật và mở web](../docs/real-hardware-guide.md).

Chạy `pnpm build` để kiểm tra kiểu TypeScript và tạo thư mục `dist`. Dùng `pnpm preview` để thử bản build với FastAPI đang chạy. Máy chủ web lắng nghe trên loopback và chuyển tiếp `/api` cùng `/ws` đến FastAPI. Cấu hình này dùng cho demo trên laptop.

Yêu cầu đọc trạng thái và ngưỡng hết thời gian chờ sau 8 giây. Nếu không đọc được trạng thái, trang báo mất kết nối API và khóa điều khiển cho đến khi nhận lại trạng thái mới. Yêu cầu gửi lệnh chờ tối đa 30 giây để đủ thời gian đồng bộ ngưỡng trước khi điều khiển. Khi hết thời gian chờ, lệnh có thể đã được ESP32 thực hiện; trang đọc lại trạng thái và không tự gửi lại lệnh.
