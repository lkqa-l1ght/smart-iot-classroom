// ============================================================================
// MODULE ĐIỀU KHIỂN GIỌNG NÓI TRÊN ESP32 (VOICE CLIENT -> RENDER HTTPS)
// - Thu tối đa 2 giây âm thanh WAV 16-bit 8 kHz vào bộ đệm tĩnh.
// - Tạm dừng MQTT TLS (giải phóng ~45 KB RAM) và bắt tay HTTPS song song lúc người dùng đang nói.
// - Gửi POST /api/voice/audio kèm X-Voice-Token, nhận lệnh trực tiếp (fan/led) và báo lên OLED.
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
// ======================== 1. BỘ ĐỆM WAV TĨNH & BIẾN TRẠNG THÁI ========================
constexpr uint32_t kSampleRate = microphone::kRecordingRate;
constexpr size_t kRecordSamples = kSampleRate * 2;
constexpr size_t kHeaderBytes = 44;
alignas(int16_t) uint8_t wavBuffer[kHeaderBytes + kRecordSamples * sizeof(int16_t)];
std::atomic<bool> busy{false};
uint32_t commandPressedMs = 0;  // Written before task creation, protected by busy.
portMUX_TYPE actionGuard = portMUX_INITIALIZER_UNLOCKED;
bool hasPendingAction = false;
Action pendingAction{};

constexpr uint32_t kStatusMs = 4000;
constexpr int kMinSpeechLevel = 160;  // See "level=" in Render logs before changing.
std::atomic<const char*> status{nullptr};
std::atomic<uint32_t> statusMs{0};
std::atomic<bool> listening{false};
int lastError = 0;  // Reported to the server with the next upload.

// ======================== 2. ĐÓNG GÓI HEADER WAV & QUẢN LÝ TẠM DỪNG MQTT ========================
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

void writeWavHeader(uint8_t* header, uint32_t dataBytes) {
    memcpy(header + 0, "RIFF", 4);
    writeLe32(header + 4, 36 + dataBytes);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    writeLe32(header + 16, 16);               // PCM chunk size
    writeLe16(header + 20, 1);                // AudioFormat = PCM
    writeLe16(header + 22, 1);                // Mono
    writeLe32(header + 24, kSampleRate);      // SampleRate = 8000 Hz
    writeLe32(header + 28, kSampleRate * 2);  // ByteRate = SampleRate * 1 * 2
    writeLe16(header + 32, 2);                // BlockAlign = 2
    writeLe16(header + 34, 16);               // BitsPerSample = 16
    memcpy(header + 36, "data", 4);
    writeLe32(header + 40, dataBytes);
}

// HTTPClient::begin() closes an already connected socket on a host change.
// Parse the URL first, then use the same connection path as POST during capture.
class VoiceHttpClient : public HTTPClient {
public:
    using HTTPClient::connect;
};

struct VoiceNetworkGuard {
    const wifi_ps_type_t previousSleep = WiFi.getSleep();

    VoiceNetworkGuard() {
        // Receive TLS and HTTP packets immediately while the mic is active.
        if (previousSleep != WIFI_PS_NONE) WiFi.setSleep(WIFI_PS_NONE);
        classroom::pauseNetwork();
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

// ======================== 3. LUỒNG THU ÂM, GỬI HTTPS VÀ NHẬN LỆNH ========================
// All TLS objects live in this function so their destructors run BEFORE
// vTaskDelete(), which never returns. Otherwise every command leaks a session.
void runCommand() {
    const uint32_t startedMs = commandPressedMs;
    if (!microphone::startRecording(reinterpret_cast<int16_t*>(wavBuffer + kHeaderBytes), kRecordSamples)) {
        fail("MIC FAIL", -100);
        return;
    }
    listening.store(true);

    const uint32_t pauseStartMs = millis();
    VoiceNetworkGuard networkGuard;
    const uint32_t pausedMs = millis();
    NetworkClientSecure client;
    client.setInsecure();  // Saves RAM, but does not verify the server certificate.
    client.setHandshakeTimeout(12);
    VoiceHttpClient http;
    http.setReuse(true);
    http.setConnectTimeout(8000);
    http.setTimeout(30000);
    const bool initialized = http.begin(client, credentials::kVoiceApiUrl);
    const bool preconnected = initialized && http.connect();
    const uint32_t connectedMs = millis();
    if (preconnected) client.setNoDelay(true);

    int level = 0;
    const size_t samples = microphone::finishRecording(level);
    listening.store(false);
    showStatus("WAIT SERVER");
    if (!samples) {
        client.stop();
        fail("MIC FAIL", -101);
        return;
    }
    if (level < kMinSpeechLevel) {
        client.stop();
        fail("SPEAK LOUDER", -102);
        return;
    }

    if (!initialized) {
        fail("CONN FAIL", -1);
        return;
    }
    const size_t dataBytes = samples * sizeof(int16_t);
    writeWavHeader(wavBuffer, dataBytes);
    http.setConnectTimeout(12000);
    char diagnostics[96];
    const uint32_t audioMs = samples * 1000 / kSampleRate;
    snprintf(diagnostics, sizeof(diagnostics), "level=%d,heap=%u,last=%d,audio_ms=%u,ready_ms=%u", level,
             static_cast<unsigned>(ESP.getFreeHeap()), lastError, audioMs, millis() - startedMs);

    int code = -1;
    String body;
    const uint32_t postMs = millis();
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0 && !http.begin(client, credentials::kVoiceApiUrl)) break;
        http.addHeader("Content-Type", "audio/wav");
        http.addHeader("X-Voice-Token", credentials::kVoiceToken);
        http.addHeader("X-Device-Audio", diagnostics);
        const uint32_t started = millis();
        code = http.POST(wavBuffer, kHeaderBytes + dataBytes);
        if (code == 200) body = http.getString();
        http.end();
        client.stop();
        // Retry only quick transport failures. Safe: this endpoint only returns a decision.
        if (attempt > 0 || code > 0 || millis() - started > 8000) break;
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    Serial.printf("Voice: audio=%u ms, MQTT pause=%u ms, TLS=%u ms (ok=%d), ready=%u ms, POST=%u ms, code=%d\n",
                  audioMs, pausedMs - pauseStartMs, connectedMs - pausedMs, preconnected,
                  postMs - startedMs, millis() - postMs, code);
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
