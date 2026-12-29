// ============================================================================
// MODULE MICRO I2S (INMP441) - ĐO MỨC ÂM THANH & THU ÂM GIỌNG NÓI
// - Đọc bus I2S 16 kHz / 32-bit stereo (kênh trái) liên tục trên Core 1.
// - Lọc thông cao (~100 Hz) loại DC/tiếng ù + lọc thông thấp FIR 11-tap hạ xuống 8 kHz.
// - Đo đỉnh âm lượng dBFS và thu tối đa 2 giây, dừng sớm sau khoảng lặng.
// ============================================================================
#include "microphone.h"
#include <Arduino.h>
#include <ESP_I2S.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace microphone {
namespace {
// ======================== 1. CẤU HÌNH CHÂN I2S & BỘ LỌC TÍN HIỆU ========================
constexpr int kClock = 14, kWordSelect = 27, kData = 39;
constexpr int kChannel = 0;  // L/R grounded. Use 1 for right.
constexpr int kRate = 2 * kRecordingRate;
I2SClass bus;
portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
float peak = NAN;
uint32_t lastValid = 0;
bool busReady = false;

std::atomic<bool> recording{false};
int16_t* recBuffer = nullptr;
size_t recTarget = 0;
size_t recWritten = 0;
SemaphoreHandle_t recDone = nullptr;

// 11-tap half-band low-pass (sum = 512), applied before 16 kHz -> 8 kHz.
constexpr int kTaps = 11;
constexpr int32_t kFir[kTaps] = {3, 0, -25, 0, 150, 256, 150, 0, -25, 0, 3};
constexpr float kHighPass = 0.96f;  // About 100 Hz at 16 kHz: removes DC and rumble.

// Estimate background from the quietest 60 ms of this recording. Recheck
// the short history as the floor drops, so speech can start on frame one.
constexpr size_t kFrameSamples = kRecordingRate / 50;  // 20 ms
constexpr size_t kMaxFrames = 100;
uint16_t frameLevels[kMaxFrames];

bool speechEnded() {
    const size_t frames = recWritten / kFrameSamples;
    if (frames > kMaxFrames) return false;
    uint32_t magnitude = 0;
    for (size_t i = recWritten - kFrameSamples; i < recWritten; ++i) {
        magnitude += std::abs(static_cast<int>(recBuffer[i]));
    }
    frameLevels[frames - 1] = magnitude / kFrameSamples;
    if (frames < 36) return false;  // At least 720 ms, even with a button click.

    int floorLevel = 256;
    for (size_t i = 2; i < frames; ++i) {
        const int mean = (frameLevels[i - 2] + frameLevels[i - 1] + frameLevels[i]) / 3;
        if (mean < floorLevel) floorLevel = mean;
    }
    const int threshold = std::max(48, floorLevel * 2);
    // Keep faint trailing consonants even when a stronger level is needed
    // to distinguish speech from a steady fan.
    const int quiet = std::max(32, floorLevel * 3 / 2);
    size_t trailing = 0;
    while (trailing < frames && frameLevels[frames - 1 - trailing] < quiet) ++trailing;
    if (trailing < 11) return false;

    size_t active = 0;
    size_t run = 0;
    size_t gap = 0;
    unsigned bursts = 0;
    for (size_t i = 0; i < frames - trailing; ++i) {
        if (frameLevels[i] >= threshold) {
            ++active;
            gap = 0;
            if (++run == 4) ++bursts;
        } else if (++gap >= 2) {
            run = 0;
        }
    }
    // Two distinct syllables can finish after 220 ms of quiet. Keep the
    // original 360 ms grace period for a single word or unclear separation.
    if (bursts >= 2 && active >= 10) return true;
    return frames >= 50 && active >= 8 && trailing >= 18;
}

// ======================== 2. TASK ĐỌC MICRO NỀN (CHẠY TRÊN CORE 1) ========================
void sample(void*) {
    int32_t frames[128][2];
    int count = 0;
    double sum = 0, squares = 0;
    float hpOut = 0, hpPrev = 0;
    int32_t history[kTaps] = {};
    int head = 0;
    bool emit = false;
    // Discard start-up transients.
    int skip = kRate / 4;
    for (;;) {
        const size_t bytes = bus.readBytes(reinterpret_cast<char*>(frames), sizeof(frames));
        const size_t frameCount = bytes / sizeof(frames[0]);
        if (frameCount == 0) {
            count = 0;
            sum = squares = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        for (size_t f = 0; f < frameCount; ++f) {
            if (skip > 0) { --skip; continue; }
            const int32_t raw24 = frames[f][kChannel] >> 8;  // Signed 24-bit, left aligned
            const double x = static_cast<double>(raw24);

            // The filters run all the time so they are settled when recording starts.
            hpOut = kHighPass * (hpOut + raw24 - hpPrev);
            hpPrev = raw24;
            history[head] = static_cast<int32_t>(hpOut);
            head = (head + 1) % kTaps;
            emit = !emit;
            if (emit && recording.load() && recWritten < recTarget) {
                int64_t acc = 0;
                for (int t = 0; t < kTaps; ++t) {
                    acc += static_cast<int64_t>(kFir[t]) * history[(head + t) % kTaps];
                }
                // /512 for the filter, then 24 -> 16 bit keeping 8x (18 dB) of digital gain,
                // so quiet speech is not quantized away before normalization.
                int32_t v = static_cast<int32_t>(acc >> (9 + 5));
                if (v > 32767) v = 32767;
                else if (v < -32768) v = -32768;
                recBuffer[recWritten++] = static_cast<int16_t>(v);
                if (recWritten >= recTarget || (recWritten % kFrameSamples == 0 && speechEnded())) {
                    recording.store(false);
                    xSemaphoreGive(recDone);
                }
            }

            sum += x;
            squares += x * x;
            if (++count < kRate / 10) continue;
            const double mean = sum / count;
            const double power = squares / count - mean * mean;
            if (power > 0) {
                const float db = fmax(-144.0, 10.0 * log10(power / (8388608.0 * 8388608.0)));
                const uint32_t now = millis();
                portENTER_CRITICAL(&guard);
                if (std::isnan(peak) || db > peak) peak = db;
                lastValid = now;
                portEXIT_CRITICAL(&guard);
            }
            count = 0;
            sum = squares = 0;
        }
    }
}
}  // namespace

// ======================== 3. KHỞI TẠO & HÀM THU ÂM GIỌNG NÓI (AUTO-GAIN) ========================
void begin() {
    recDone = xSemaphoreCreateBinary();
    bus.setPins(kClock, kWordSelect, -1, kData);
    if (!bus.begin(I2S_MODE_STD, kRate, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)) {
        Serial.println("I2S initialization failed");
        return;
    }
    if (xTaskCreatePinnedToCore(sample, "mic", 4096, nullptr, 5, nullptr, 1) != pdPASS) {
        bus.end();
        Serial.println("I2S task unavailable");
        return;
    }
    busReady = true;
}

float takePeakDbfs() {
    portENTER_CRITICAL(&guard);
    const float result = millis() - lastValid < 500 ? peak : NAN;
    peak = NAN;
    portEXIT_CRITICAL(&guard);
    return result;
}

bool startRecording(int16_t* samples, size_t count) {
    if (!busReady || !samples || count == 0 || !recDone || recording.load()) {
        return false;
    }
    xSemaphoreTake(recDone, 0);
    recBuffer = samples;
    recTarget = count;
    recWritten = 0;
    recording.store(true);
    return true;
}

bool isRecording() {
    return recording.load();
}

size_t finishRecording(int& level) {
    level = 0;
    const uint32_t timeoutMs = static_cast<uint32_t>((recTarget * 1000ULL) / kRecordingRate) + 2000;
    const bool ok = xSemaphoreTake(recDone, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
    recording.store(false);
    if (!ok || recWritten == 0 || recWritten > recTarget) {
        return 0;
    }

    // Use a percentile, not the maximum, so one button click cannot set the gain.
    static uint16_t histogram[1025];
    memset(histogram, 0, sizeof(histogram));
    for (size_t i = 0; i < recWritten; ++i) {
        const int32_t v = recBuffer[i];
        ++histogram[(v < 0 ? -v : v) >> 5];
    }
    size_t above = 0;
    int bin = 1024;
    while (bin > 0 && (above += histogram[bin]) <= recWritten / 200) --bin;
    level = bin * 32 + 16;

    float gain = 22000.0f / static_cast<float>(level);
    if (gain > 16.0f) gain = 16.0f;
    if (gain < 1.0f) gain = 1.0f;
    for (size_t i = 0; i < recWritten; ++i) {
        int32_t scaled = static_cast<int32_t>(recBuffer[i] * gain);
        if (scaled > 32767) scaled = 32767;
        else if (scaled < -32768) scaled = -32768;
        recBuffer[i] = static_cast<int16_t>(scaled);
    }
    return recWritten;
}
}  // namespace microphone
