// ============================================================================
// MODULE ĐIỀU KHIỂN GIỌNG NÓI TRÊN ESP32 (VOICE CLIENT -> RENDER HTTPS)
// - Ưu tiên độ ổn định: thu âm hoàn tất trước (tránh xung dòng RF Wi-Fi/TLS làm nhiễu mic
//   và không ngắt MQTT nếu không có tiếng nói), sau đó mới tạm dừng MQTT và gửi HTTPS sạch.
// - Thu tối đa 2.5 giây WAV G.711 mu-law 8-bit 16 kHz (40 KB), tự dừng sau 500 ms yên lặng.
// - Tự động thử lại bằng socket TLS mới hoàn toàn khi gặp lỗi mạng hoặc lỗi tạm thời 5xx.
// ============================================================================
#include "voice_client.h"
#include "classroom_mqtt.h"
#include "microphone.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include <atomic>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace voice_client {
void showStatus(const char* text);

namespace {
// ======================== 1. BỘ ĐỆM WAV MU-LAW TĨNH & BIẾN TRẠNG THÁI ========================
constexpr uint32_t kSampleRate = microphone::kRecordingRate;
constexpr size_t kRecordBytes = (kSampleRate * 25) / 10;  // Max 2.5 s @ 16 kHz mu-law (40,000 B).
constexpr size_t kHeaderBytes = 44;
uint8_t wavBuffer[kHeaderBytes + kRecordBytes];
std::atomic<bool> busy{false};
uint32_t commandPressedMs = 0;  // Written before task creation, protected by busy.
portMUX_TYPE actionGuard = portMUX_INITIALIZER_UNLOCKED;
bool hasPendingAction = false;
Action pendingAction{};

constexpr uint32_t kStatusMs = 4000;
constexpr int kMinSpeechLevel = 28;  // Peak 20 ms frame level in >> 7 scale; allows quiet/distant speech.
std::atomic<const char*> status{nullptr};
std::atomic<uint32_t> statusMs{0};
std::atomic<bool> listening{false};
int lastError = 0;  // Reported to the server with the next upload.

// ======================== 2. ĐÓNG GÓI HEADER WAV MU-LAW & TẠM DỪNG MQTT ========================
void writeLe16(uint8_t* dst, uint16_t value) {
    dst[0] = value & 0xFF;
    dst[1] = (value >> 8) & 0xFF;
}

void writeLe32(uint8_t* dst, uint32_t value) {
    dst[0] = value & 0xFF;
    dst[1] = (value >> 8) & 0xFF;
    dst[2] = (value >> 16) & 0xFF;
    dst[3] = (value >> 24) & 0xFF;
}

void writeMulawWavHeader(uint8_t* header, uint32_t dataBytes) {
    memcpy(header + 0, "RIFF", 4);
    writeLe32(header + 4, 36 + dataBytes);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    writeLe32(header + 16, 16);           // fmt chunk size
    writeLe16(header + 20, 7);            // AudioFormat = 7 (WAVE_FORMAT_MULAW)
    writeLe16(header + 22, 1);            // Mono
    writeLe32(header + 24, kSampleRate);  // SampleRate = 16000 Hz
    writeLe32(header + 28, kSampleRate);  // ByteRate = SampleRate * 1 * 1
    writeLe16(header + 32, 1);            // BlockAlign = 1
    writeLe16(header + 34, 8);            // BitsPerSample = 8
    memcpy(header + 36, "data", 4);
    writeLe32(header + 40, dataBytes);
}

struct VoiceNetworkGuard {
    const wifi_ps_type_t previousSleep = WiFi.getSleep();

    VoiceNetworkGuard() {
        if (previousSleep != WIFI_PS_NONE) WiFi.setSleep(WIFI_PS_NONE);
        classroom::pauseNetwork();
        // Give lwIP/mbedTLS a brief moment to reclaim MQTT TLS heap before opening HTTPS.
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    ~VoiceNetworkGuard() {
        if (previousSleep != WIFI_PS_NONE) WiFi.setSleep(previousSleep);
        classroom::resumeNetwork();
    }
};

void fail(const char* text, int error) {
    lastError = error;
    showStatus(text);
    Serial.printf("Voice: %s (%d)\n", text, error);
}

bool isRetryableHttpCode(int code) {
    return code < 0 || code == 408 || code == 502 || code == 503 || code == 504;
}

// ======================== 3. LUỒNG THU ÂM -> GỬI HTTPS SẠCH -> NHẬN LỆNH ========================
// All TLS objects live in local scopes so their destructors run BEFORE vTaskDelete().
void runCommand() {
    const uint32_t startedMs = commandPressedMs;
    if (!microphone::startRecording(wavBuffer + kHeaderBytes, kRecordBytes)) {
        fail("MIC FAIL", -100);
        return;
    }
    listening.store(true);

    // Step 1: Finish recording completely before starting HTTPS to avoid RF power-rail noise
    // on the INMP441 and avoid pausing MQTT unnecessarily when no speech is detected.
    int level = 0;
    const size_t dataBytes = microphone::finishRecording(level);
    listening.store(false);
    showStatus("WAIT SERVER");
    if (!dataBytes) {
        fail("MIC FAIL", -101);
        return;
    }
    if (level < kMinSpeechLevel) {
        fail("SPEAK LOUDER", -102);
        return;
    }

    writeMulawWavHeader(wavBuffer, dataBytes);
    const uint32_t audioMs = dataBytes * 1000 / kSampleRate;

    // Step 2: Pause MQTT TLS, then upload over a fresh HTTPS session with clean retry.
    const uint32_t pauseStartMs = millis();
    VoiceNetworkGuard networkGuard;
    const uint32_t pausedMs = millis();

    char diagnostics[96];
    snprintf(diagnostics, sizeof(diagnostics), "level=%d,heap=%u,last=%d,audio_ms=%u,ready_ms=%u", level,
             static_cast<unsigned>(ESP.getFreeHeap()), lastError, audioMs, millis() - startedMs);

    int code = -1;
    String body;
    const uint32_t postStartMs = millis();
    for (int attempt = 0; attempt < 2; ++attempt) {
        NetworkClientSecure client;
        client.setInsecure();  // Saves RAM, does not verify the server certificate.
        client.setHandshakeTimeout(15);
        HTTPClient http;
        http.setReuse(false);
        http.setConnectTimeout(12000);
        http.setTimeout(30000);
        if (!http.begin(client, credentials::kVoiceApiUrl)) {
            code = -1;
            break;
        }
        http.addHeader("Content-Type", "audio/wav");
        http.addHeader("X-Voice-Token", credentials::kVoiceToken);
        http.addHeader("X-Device-Audio", diagnostics);
        const uint32_t attemptStart = millis();
        code = http.POST(wavBuffer, kHeaderBytes + dataBytes);
        if (code == 200) {
            body = http.getString();
        }
        http.end();
        client.stop();

        if (!isRetryableHttpCode(code) || attempt > 0 || millis() - attemptStart > 15000) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(350));
    }

    Serial.printf("Voice: audio=%u ms (%u B), level=%d, MQTT pause=%u ms, POST=%u ms, total=%u ms, code=%d\n",
                  audioMs, static_cast<unsigned>(kHeaderBytes + dataBytes), level,
                  pausedMs - pauseStartMs, millis() - postStartMs, millis() - startedMs, code);
    if (code != 200) {
        fail(code == 401 ? "BAD TOKEN"
             : code == 422 ? "NOT CLEAR"
             : code == 502 ? "AI FAIL"
             : code == -1 ? "CONN FAIL"
             : (code == -2 || code == -3) ? "SEND FAIL"
             : (code == -4 || code == -5) ? "CONN LOST"
             : code == -11 ? "TIME OUT"
             : code < 0 ? "NO SERVER"
                        : "SERVER FAIL",
             code);
        return;
    }
    JsonDocument doc;
    const bool parsed = !deserializeJson(doc, body) && doc["requested_state"].is<bool>();
    const char* actuator = parsed ? (doc["actuator"] | "") : "";
    const bool isFan = strcmp(actuator, "fan") == 0;
    if (!isFan && strcmp(actuator, "led") != 0) {
        fail("SERVER FAIL", code);
        return;
    }
    const bool on = doc["requested_state"].as<bool>();
    lastError = 0;
    // The main loop reports success only after checking MANUAL and writing GPIO.
    portENTER_CRITICAL(&actionGuard);
    pendingAction = {isFan, on, startedMs};
    hasPendingAction = true;
    portEXIT_CRITICAL(&actionGuard);
}

void voiceTask(void*) {
    runCommand();
    listening.store(false);
    statusMs.store(millis());  // The result stays visible from now.
    busy.store(false);
    vTaskDelete(nullptr);
}
}  // namespace

// ======================== 4. GIAO DIỆN CÔNG KHAI CHO CHƯƠNG TRÌNH CHÍNH & OLED ========================
void showStatus(const char* text) {
    statusMs.store(millis());
    status.store(text);
}

const char* statusText() {
    if (listening.load()) {
        return microphone::isRecording() ? "SPEAK NOW" : "WAIT SERVER";
    }
    if (!busy.load() && millis() - statusMs.load() > kStatusMs) {
        return nullptr;
    }
    return status.load();
}

void trigger(uint32_t pressedMs) {
    if (busy.load()) {
        return;
    }
    if (credentials::kVoiceApiUrl[0] == '\0' || credentials::kVoiceToken[0] == '\0') {
        showStatus("NO TOKEN");
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        showStatus("NO WIFI");
        return;
    }
    if (busy.exchange(true)) {
        return;
    }
    commandPressedMs = pressedMs;
    showStatus("SPEAK NOW");
    if (xTaskCreate(voiceTask, "voice-cmd", 8192, nullptr, 1, nullptr) != pdPASS) {
        busy.store(false);
        fail("LOW MEMORY", -103);
    }
}

bool isBusy() {
    return busy.load();
}

bool takeAction(Action& action) {
    portENTER_CRITICAL(&actionGuard);
    if (!hasPendingAction) {
        portEXIT_CRITICAL(&actionGuard);
        return false;
    }
    action = pendingAction;
    hasPendingAction = false;
    portEXIT_CRITICAL(&actionGuard);
    return true;
}
}  // namespace voice_client
