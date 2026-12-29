// ============================================================================
// DRIVER CẢM BIẾN NHIỆT ĐỘ & ĐỘ ẨM AHT20 (GIAO TIẾP I2C ĐỊA CHỈ 0x38)
// - Đo kiểu không chặn (non-blocking): gọi startMeasurement() rồi pollMeasurement() sau ~80 ms.
// - Có kiểm tra mã CRC-8 để loại bỏ gói dữ liệu bị nhiễu trên dây I2C.
// ============================================================================
#include "aht20_sensor.h"

#include <Arduino.h>
#include <Wire.h>

namespace classroom_aht20 {
namespace {

constexpr uint8_t kAddress = 0x38;
constexpr uint8_t kBusy = 0x80;
constexpr uint8_t kCalibrated = 0x08;
constexpr uint32_t kConversionMs = 80;
constexpr uint32_t kPollIntervalMs = 10;
constexpr uint32_t kConversionTimeoutMs = 200;

uint32_t startedMs = 0;
uint32_t lastPollMs = 0;

bool readBytes(uint8_t* data, size_t count) {
    if (Wire.requestFrom(kAddress, count) != count) {
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        data[index] = static_cast<uint8_t>(Wire.read());
    }
    return true;
}

bool writeCommand(const uint8_t* command, size_t size) {
    Wire.beginTransmission(kAddress);
    const size_t written = Wire.write(command, size);
    return Wire.endTransmission() == 0 && written == size;
}

uint8_t calculateCrc(const uint8_t* data, size_t size) {
    uint8_t crc = 0xFF;
    for (size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80) != 0 ? (crc << 1) ^ 0x31 : crc << 1;
        }
    }
    return crc;
}

}  // namespace

// Gửi lệnh bắt đầu đo nhiệt độ & độ ẩm (tự khởi tạo hiệu chuẩn nếu AHT20 chưa calibrated).
bool startMeasurement() {
    uint8_t status = 0;
    if (!readBytes(&status, 1) || (status & kBusy) != 0) {
        return false;
    }

    if ((status & kCalibrated) == 0) {
        const uint8_t initialize[] = {0xBE, 0x08, 0x00};
        writeCommand(initialize, sizeof(initialize));
        delay(10);
        // Check the resulting status because some AHT20s NACK the init command.
        if (!readBytes(&status, 1) || (status & (kBusy | kCalibrated)) != kCalibrated) {
            return false;
        }
    }

    const uint8_t trigger[] = {0xAC, 0x33, 0x00};
    if (!writeCommand(trigger, sizeof(trigger))) {
        return false;
    }
    startedMs = millis();
    lastPollMs = startedMs;
    return true;
}

// Kiểm tra kết quả đo sau >= 80 ms, xác thực CRC-8 và chuyển đổi 20-bit sang °C và %RH.
ReadResult pollMeasurement(float& temperatureC, float& humidityPercent) {
    const uint32_t now = millis();
    const uint32_t elapsed = now - startedMs;
    if (elapsed >= kConversionTimeoutMs) {
        return ReadResult::Failed;
    }
    if (elapsed < kConversionMs || now - lastPollMs < kPollIntervalMs) {
        return ReadResult::Waiting;
    }
    lastPollMs = now;

    uint8_t status = 0;
    if (!readBytes(&status, 1)) {
        return ReadResult::Failed;
    }
    if ((status & kBusy) != 0) {
        return ReadResult::Waiting;
    }

    uint8_t frame[7];
    if (!readBytes(frame, sizeof(frame)) || (frame[0] & (kBusy | kCalibrated)) != kCalibrated ||
        calculateCrc(frame, sizeof(frame) - 1) != frame[6]) {
        return ReadResult::Failed;
    }

    // Humidity and temperature are packed as adjacent, big-endian 20-bit values.
    const uint32_t rawHumidity = (uint32_t{frame[1]} << 12) | (uint32_t{frame[2]} << 4) | (frame[3] >> 4);
    const uint32_t rawTemperature = (uint32_t{frame[3] & 0x0Fu} << 16) | (uint32_t{frame[4]} << 8) | frame[5];
    constexpr float kCounts = 1048576.0f;
    const float temperature = rawTemperature * (200.0f / kCounts) - 50.0f;
    if (temperature < -40.0f || temperature > 85.0f) {
        return ReadResult::Failed;
    }
    temperatureC = temperature;
    humidityPercent = rawHumidity * (100.0f / kCounts);
    return ReadResult::Ready;
}

}  // namespace classroom_aht20
