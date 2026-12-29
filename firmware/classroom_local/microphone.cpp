// ============================================================================
// MODULE MICRO I2S (INMP441) - ĐO MỨC ÂM THANH & THU ÂM GIỌNG NÓI 16 kHz MU-LAW
// - Đọc bus I2S 16 kHz / 32-bit stereo (kênh trái) liên tục trên Core 1.
// - Lọc thông cao (~100 Hz) loại DC/tiếng ù, giữ nguyên 16 kHz và nén G.711 mu-law 8-bit
//   (dải động logarit 14-bit, không clipping khi nói gần, nhẹ bằng 1/2 PCM 16-bit).
// - Bỏ 50 ms đầu tránh tiếng click nút bấm, VAD nền động (không kẹt khi quạt chạy)
//   và tự cắt khoảng lặng thừa đầu/cuối trước khi gửi lên server.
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
// ======================== 1. CẤU HÌNH CHÂN I2S, LỌC & NÉN MU-LAW ========================
constexpr int kClock = 14, kWordSelect = 27, kData = 39;
constexpr int kChannel = 0;  // L/R grounded. Use 1 for right.
constexpr int kRate = kRecordingRate;
I2SClass bus;
portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
float peak = NAN;
uint32_t lastValid = 0;
bool busReady = false;

std::atomic<bool> recording{false};
uint8_t* recBuffer = nullptr;
size_t recTarget = 0;
size_t recWritten = 0;
size_t recClickSkip = 0;
SemaphoreHandle_t recDone = nullptr;

// ~100 Hz high-pass at 16 kHz: removes DC offset and low-frequency fan rumble.
constexpr float kHighPass = 0.96f;
// Discard the first 50 ms after trigger to suppress mechanical switch clicks.
constexpr size_t kClickSkipSamples = kRecordingRate / 20;

// 20 ms VAD frames (320 samples @ 16 kHz). Max 2.3 s = 115 frames.
constexpr size_t kFrameSamples = kRecordingRate / 50;
constexpr size_t kMaxFrames = 125;
uint16_t frameLevels[kMaxFrames];
uint32_t frameAbsSum = 0;
size_t frameSamplePos = 0;

// ITU-T G.711 mu-law encoder: preserves 14-bit dynamic range in 1 byte/sample.
uint8_t encodeUlaw(int16_t pcm) {
    constexpr int kBias = 0x84;
    constexpr int kClip = 32635;
    int sample = pcm;
    uint8_t sign = 0;
    if (sample < 0) {
        sign = 0x80;
        sample = -sample;
    }
    if (sample > kClip) {
        sample = kClip;
    }
    sample += kBias;
    int exponent = 7;
    for (int mask = 0x4000; exponent > 0 && (sample & mask) == 0; --exponent, mask >>= 1) {}
    const int mantissa = (sample >> (exponent + 3)) & 0x0F;
    return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

struct VadStats {
    uint32_t floorLevel;
    uint32_t threshold;
    uint32_t quiet;
    uint32_t peakLevel;
    int firstActive;
    int lastActive;
    size_t active;
    size_t trailing;
    unsigned bursts;
};

VadStats analyzeFrames(size_t frames) {
    VadStats stats{65535, 45, 30, 0, -1, -1, 0, 0, 0};
    if (frames < 3) {
        for (size_t i = 0; i < frames; ++i) {
            if (frameLevels[i] > stats.peakLevel) stats.peakLevel = frameLevels[i];
        }
        stats.floorLevel = stats.peakLevel;
        return stats;
    }

    // Dynamic noise floor from the quietest 60 ms window (works even with a running fan).
    for (size_t i = 2; i < frames; ++i) {
        const uint32_t mean = (static_cast<uint32_t>(frameLevels[i - 2]) +
                               frameLevels[i - 1] + frameLevels[i]) / 3;
        if (mean < stats.floorLevel) stats.floorLevel = mean;
    }
    for (size_t i = 0; i < frames; ++i) {
        if (frameLevels[i] > stats.peakLevel) stats.peakLevel = frameLevels[i];
    }

    stats.threshold = std::max<uint32_t>(45, (stats.floorLevel * 12) / 5 + 18);
    stats.quiet = std::max<uint32_t>(30, (stats.floorLevel * 8) / 5 + 12);

    while (stats.trailing < frames && frameLevels[frames - 1 - stats.trailing] < stats.quiet) {
        ++stats.trailing;
    }

    size_t run = 0;
    size_t gap = 0;
    for (size_t i = 0; i < frames - stats.trailing; ++i) {
        if (frameLevels[i] >= stats.threshold) {
            if (stats.firstActive < 0) stats.firstActive = static_cast<int>(i);
            stats.lastActive = static_cast<int>(i);
            ++stats.active;
            gap = 0;
            if (++run == 4) ++stats.bursts;  // 80 ms sustained speech
        } else if (++gap >= 3) {             // 60 ms inter-syllable pause
            run = 0;
        }
    }
    return stats;
}

bool speechEnded(size_t frames) {
    if (frames < 28 || frames > kMaxFrames) {  // Minimum 560 ms after click skip.
        return false;
    }
    const VadStats stats = analyzeFrames(frames);
    // Stop early at 1.8 s if the user stayed silent.
    if (frames >= 90 && stats.active < 3) {
        return true;
    }
    if (stats.firstActive < 0 || stats.trailing < 13) {  // Need at least 260 ms quiet tail.
        return false;
    }
    const size_t speechSpan = static_cast<size_t>(stats.lastActive - stats.firstActive + 1);
    // Two distinct syllables (typical Vietnamese 2-word command) -> stop after 260 ms quiet.
    if (stats.bursts >= 2 && speechSpan >= 17 && stats.active >= 10) {
        return true;
    }
    // Single continuous speech envelope -> stop after 340 ms quiet.
    return stats.active >= 14 && speechSpan >= 19 && stats.trailing >= 17;
}

// ======================== 2. TASK ĐỌC MICRO NỀN (CHẠY TRÊN CORE 1) ========================
void sample(void*) {
    int32_t frames[128][2];
    int count = 0;
    double sum = 0, squares = 0;
    float hpOut = 0, hpPrev = 0;
    // Discard I2S start-up transients.
    int skip = kRate / 4;
    for (;;) {
        const size_t bytes = bus.readBytes(reinterpret_cast<char*>(frames), sizeof(frames));
        const size_t frameCount = bytes / sizeof(frames[0]);
        if (frameCount == 0) {
            count = 0;
            sum = squares = 0;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        for (size_t f = 0; f < frameCount; ++f) {
            if (skip > 0) { --skip; continue; }
            const int32_t raw24 = frames[f][kChannel] >> 8;  // Signed 24-bit, left aligned
            const double x = static_cast<double>(raw24);

            // Keep the high-pass filter settled continuously so recording starts cleanly.
            hpOut = kHighPass * (hpOut + raw24 - hpPrev);
            hpPrev = raw24;

            if (recording.load() && recWritten < recTarget) {
                if (recClickSkip > 0) {
                    --recClickSkip;
                } else {
                    // 24-bit -> 16-bit with +6 dB gain (>> 7): prevents hard-clipping up to -6 dBFS
                    // while mu-law preserves full 14-bit dynamic range for quiet voices.
                    int32_t v = static_cast<int32_t>(hpOut) >> 7;
                    if (v > 32767) v = 32767;
                    else if (v < -32768) v = -32768;

                    recBuffer[recWritten++] = encodeUlaw(static_cast<int16_t>(v));
                    frameAbsSum += static_cast<uint32_t>(v < 0 ? -v : v);
                    if (++frameSamplePos >= kFrameSamples) {
                        const size_t frameIdx = (recWritten / kFrameSamples) - 1;
                        if (frameIdx < kMaxFrames) {
                            const uint32_t avg = frameAbsSum / kFrameSamples;
                            frameLevels[frameIdx] = static_cast<uint16_t>(avg > 65535 ? 65535 : avg);
                        }
                        frameAbsSum = 0;
                        frameSamplePos = 0;
                        if (recWritten >= recTarget || speechEnded(recWritten / kFrameSamples)) {
                            recording.store(false);
                            xSemaphoreGive(recDone);
                        }
                    } else if (recWritten >= recTarget) {
                        recording.store(false);
                        xSemaphoreGive(recDone);
                    }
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

// ======================== 3. KHỞI TẠO & HÀM THU ÂM GIỌNG NÓI ========================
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

bool startRecording(uint8_t* buffer, size_t maxBytes) {
    if (!busReady || !buffer || maxBytes == 0 || !recDone || recording.load()) {
        return false;
    }
    xSemaphoreTake(recDone, 0);
    recBuffer = buffer;
    recTarget = maxBytes;
    recWritten = 0;
    recClickSkip = kClickSkipSamples;
    frameAbsSum = 0;
    frameSamplePos = 0;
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

    const size_t totalFrames = std::min(recWritten / kFrameSamples, kMaxFrames);
    const VadStats stats = analyzeFrames(totalFrames);
    level = static_cast<int>(stats.peakLevel);

    // Trim long leading/trailing silence (keep 120 ms before speech and 160 ms after)
    // to shrink HTTPS payload and speed up server-side decoding.
    if (stats.firstActive >= 0 && stats.lastActive >= stats.firstActive) {
        const size_t startFrame = stats.firstActive > 6 ? static_cast<size_t>(stats.firstActive - 6) : 0;
        const size_t endFrame = std::min(totalFrames, static_cast<size_t>(stats.lastActive + 9));
        const size_t startByte = startFrame * kFrameSamples;
        const size_t trimmedBytes = (endFrame - startFrame) * kFrameSamples;
        if (trimmedBytes >= kFrameSamples * 12 && startByte + trimmedBytes <= recWritten) {
            if (startByte > 0) {
                memmove(recBuffer, recBuffer + startByte, trimmedBytes);
            }
            return trimmedBytes;
        }
    }
    return recWritten;
}
}  // namespace microphone
