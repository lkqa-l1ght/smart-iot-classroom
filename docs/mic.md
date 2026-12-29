# Đấu và thử mic I²S trên ESP32-WROOM-32

Firmware dùng I²S chuẩn Philips, 16 kHz, hai khe 32 bit, lấy 24 bit cao của kênh trái. Mẫu tham chiếu là [INMP441 của TDK](https://product.tdk.com/system/files/dam/doc/product/sw_piezo/mic/mems-mic/data_sheet/inmp441.pdf). Nếu module khác, đối chiếu điện áp, chuẩn truyền và chân chọn kênh với mã in trên mạch trước khi cấp nguồn.

## Đấu dây

Ngắt USB và nguồn quạt. Đấu theo chữ in trên module và số GPIO trên board, dùng dây ngắn.

| Mic | ESP32 | Công dụng |
| --- | --- | --- |
| VDD hoặc 3V3 | 3V3 | Nguồn 3,3 V, tránh hàng V đang ở 5 V |
| GND | GND | Mass chung |
| SCK hoặc BCLK | D14 | Xung bit từ ESP32 |
| WS hoặc LRCLK | D27 | Xung chọn kênh từ ESP32 |
| SD hoặc DOUT | VN / SVN / GPIO39 | Dữ liệu từ mic vào ESP32 |
| L/R hoặc SEL nếu có | GND | Chọn kênh trái cho INMP441 |

Giữ VP (GPIO36) cho TEMT6000. Với INMP441, nếu module chưa có điện trở kéo xuống SD, thêm 100 kΩ từ SD tới GND theo sơ đồ của TDK. Không để L/R trôi. Nếu module cố định kênh phải, đổi `kChannel` thành 1 trong [microphone.cpp](../firmware/classroom_local/microphone.cpp) rồi nạp lại. Tránh đặt lỗ thu sát quạt hoặc bị che bởi đế.

## Nạp và kiểm tra

1. Mở [sketch chính](../firmware/classroom_local/classroom_local.ino) trong Arduino IDE với ESP32 Dev Module và Arduino ESP32 core 3.3.12. Thư viện ESP_I2S đi kèm core. Chọn đúng COM, nạp sketch và mở Serial Monitor 115200 baud.
2. Để phòng yên và tắt quạt trong MANUAL. Ghi ba dòng `Mic: … dBFS` cách nhau khoảng 5 giây. Nói gần mic trong 5–10 giây, sau đó giữ yên thêm 10 giây. Mức khi nói phải tăng về phía 0 và giảm lại sau khi yên. Ví dụ −35 dBFS mạnh hơn −60 dBFS. Lặp lại khi bật quạt để đánh giá nhiễu.
3. Mở dashboard Render, xem thẻ **Âm thanh** và chọn **Âm thanh** ở biểu đồ. So sánh số đo cùng chu kỳ với Serial và trường `mic_dbfs` ở `/api/sensors/latest` trên địa chỉ Render. Tải lại trang để kiểm tra lịch sử. [Hướng dẫn mở dashboard](real-hardware-guide.md#3-vào-web-để-điều-khiển)
4. Thử thiếu mic bằng cách ngắt nguồn, tháo module nhưng giữ điện trở kéo xuống SD, rồi cấp nguồn lại. Khi dữ liệu không đổi, Serial báo `Mic: no signal`, web hiện dấu gạch và các số đo khác vẫn cập nhật. Chân SD thả nổi có thể sinh số đo giả. Tắt nguồn trước khi lắp lại.

## Đo thời gian phản hồi lệnh giọng nói

Chọn MANUAL, nhấn BOOT hoặc chọn VOICE rồi nói “bật đèn”, “tắt đèn”, “bật quạt” hoặc “tắt quạt”. Khi ESP32 ghi tín hiệu GPIO, OLED hiện kết quả trong khoảng 4 giây. Ví dụ `FAN ON  1450 MS` nghĩa là mất 1,45 giây từ lúc phát hiện nhấn nút đến khi xuất tín hiệu bật quạt. Thời gian này bao gồm 30 ms chống dội phím. Thời gian quạt tăng tốc nằm ngoài phép đo.

Mic thu tối đa 2 giây. Firmware xét từng khung 20 ms, ước lượng nền từ 60 ms yên nhất. Khi phát hiện hai cụm âm rõ với tổng thời gian hoạt động từ 200 ms, mic có thể dừng sớm từ 720 ms sau khi đã có 220 ms yên lặng. Trường hợp khó tách từ, mic chờ tối thiểu 1 giây và 360 ms yên lặng. Nhiễu lớn hoặc người nói bắt đầu muộn có thể khiến mic thu đủ 2 giây.

Backend dùng mô hình [Vosk tiếng Việt](https://alphacephei.com/vosk/models) nạp một lần khi khởi động. Bản Docker tự tải mô hình lúc build. Khi chạy cục bộ, giải nén `vosk-model-small-vn-0.4` vào `backend/data/` hoặc đặt `VOICE_MODEL_DIR` tới thư mục mô hình. Nếu thiếu mô hình, backend dùng dịch vụ nhận dạng đã cấu hình. Lệnh rõ được xử lý trực tiếp trên server. Khi cần xác nhận, backend so khớp bản chép từ Gemini với hành động và thiết bị dự kiến. Nếu gặp `NOT CLEAR`, nói lại cả hai từ.

Để kiểm tra mục tiêu dưới 2 giây, thử mỗi lệnh ít nhất 5 lần, cả khi quạt đang chạy và đang tắt. Ghi riêng thời gian trên OLED, số lần bị từ chối và số lần nhận sai. Kiểm tra thêm “đừng bật đèn” và “không tắt quạt” để xác nhận đầu ra giữ nguyên. Đo riêng lần đầu khi máy chủ vừa thức dậy.

Trên Serial Monitor 115200 baud, đọc dòng `Voice:` sau khi gửi lệnh.

- `audio` là độ dài bản thu. `MQTT pause` là thời gian chờ nhường bộ nhớ cho HTTPS. `TLS` là thời gian chuẩn bị kết nối, với `ok=1` khi đã kết nối trước lúc gửi.
- `ready` đo từ khi phát hiện nhấn nút đến khi sẵn sàng gửi. Thu âm và kết nối chạy song song nên không cộng các thời gian trên.
- `POST` gồm gửi âm thanh, chờ máy chủ nhận dạng, nhận phản hồi và thử lại nếu có. `applied in` là tổng thời gian hiển thị trên OLED.

## Cách đọc và xử lý lỗi

ESP32 loại thành phần một chiều, tính RMS từng 100 ms và gửi mức lớn nhất trong mỗi chu kỳ khoảng 5 giây. Một tiếng động ngắn có thể chi phối cả chu kỳ. dBFS là mức tín hiệu số so với toàn thang. Để suy ra dB SPL trong phòng cần hiệu chuẩn riêng. Khi bạn kích hoạt lệnh giọng nói ở MANUAL, ESP32 gửi bản thu WAV đến máy chủ để nhận dạng.

- Nếu Serial báo `no signal`, kiểm tra SD ở VN, nguồn 3V3, GND, SCK/WS và kênh L/R. Nếu báo `I2S initialization failed`, kiểm tra chân có bị dùng trùng và phiên bản core.
- Nếu Serial có số nhưng web thiếu mẫu, kiểm tra MQTT và hai cảm biến AHT20, TEMT6000. Firmware chỉ gửi mẫu tổng hợp khi cả hai đọc hợp lệ. Nếu API chưa có trường mic, khởi động lại backend mới và kiểm tra firmware đã nạp.
- Nếu mức gần như cố định, kiểm tra lỗ mic, dây mass, tiếng quạt và thử lại ở hai khoảng cách. Ghi số đo thật trước khi kết luận độ nhạy.
