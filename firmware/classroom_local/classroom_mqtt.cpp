// ============================================================================
// MODULE MẠNG WI-FI & MQTT TLS (EMQX CLOUD)
// - Chạy trên FreeRTOS task riêng ("classroom-net") để không chặn vòng lặp cảm biến/OLED.
// - Kết nối Wi-Fi STA, đồng bộ giờ NTP (phục vụ xác thực chứng chỉ TLS cổng 8883).
// - Gửi telemetry/state/status lên broker và nhận lệnh từ topic command.
// - Hỗ trợ pauseNetwork()/resumeNetwork() để nhường ~45 KB RAM mbedTLS cho HTTPS giọng nói.
// ============================================================================
#include "classroom_mqtt.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace classroom {
namespace {

// ======================== 1. CẤU HÌNH TOPIC MQTT & HÀNG ĐỢI ========================
constexpr char kDeviceId[] = "esp32_01";
constexpr char kTelemetryTopic[] = "classroom/esp32_01/telemetry";
constexpr char kStatusTopic[] = "classroom/esp32_01/status";
constexpr char kStateTopic[] = "classroom/esp32_01/state";
constexpr char kCommandTopic[] = "classroom/esp32_01/command";
constexpr uint32_t kHeartbeatMs = 5000;
constexpr uint32_t kRetryMs = 5000;
constexpr uint32_t kWifiRetryMs = 15000;
constexpr size_t kJsonBufferSize = 512;
constexpr time_t kEarliestValidTime = 1704067200;  // 2024-01-01 UTC.

struct Telemetry {
    uint32_t session;
    uint32_t seq;
    float temperature;
    float humidity;
    float light;
    float micDbfs;
    time_t timestamp;
};

struct Result {
    char id[kCommandIdSize];
    uint32_t session;
    Outcome outcome;
};

QueueHandle_t telemetryQueue = nullptr;
QueueHandle_t stateQueue = nullptr;
QueueHandle_t commandQueue = nullptr;
QueueHandle_t resultQueue = nullptr;
std::atomic<uint32_t> connectedSession{0};
std::atomic<bool> pauseRequested{false};
std::atomic<bool> pausedState{false};
std::atomic<bool> taskRunning{false};
uint32_t sampleSequence = 0;

// Only the network task accesses the MQTT client and this connection state.
constexpr bool secureBroker = credentials::kBrokerPort == 8883;
WiFiClient plainSocket;
NetworkClientSecure secureSocket;
Client& socketClient = secureBroker ? static_cast<Client&>(secureSocket) : static_cast<Client&>(plainSocket);
PubSubClient mqtt(socketClient);
char bootId[17];
char sessionId[26];
uint32_t sessionSequence = 0;
uint32_t stateSequence = 0;
State latestState{};
Result latestResult{};

const char* outcomeName(Outcome outcome) {
    switch (outcome) {
        case Outcome::Applied: return "applied";
        case Outcome::Expired: return "expired";
        case Outcome::ConfigRequired: return "settings_required";
        case Outcome::AutoMode: return "auto_mode";
        case Outcome::StaleSettings: return "stale_settings";
        case Outcome::Busy: return "busy";
        case Outcome::Invalid: return "invalid";
    }
    return "invalid";
}

// ======================== 2. ĐÓNG GÓI & GỬI BẢN TIN JSON LÊN BROKER ========================
bool publishJson(const char* topic, const JsonDocument& document, bool retained = false) {
    char payload[kJsonBufferSize];
    if (document.overflowed() || measureJson(document) >= sizeof(payload)) {
        Serial.println("MQTT JSON output exceeds buffer");
        return false;
    }
    serializeJson(document, payload, sizeof(payload));
    return mqtt.publish(topic, payload, retained);
}

bool publishHeartbeat() {
    JsonDocument document;
    document["device_id"] = kDeviceId;
    document["session_id"] = sessionId;
    document["online"] = true;
    document["uptime_ms"] = uptimeMs();
    return publishJson(kStatusTopic, document, true);
}

bool publishState() {
    JsonDocument document;
    document["device_id"] = kDeviceId;
    document["session_id"] = sessionId;
    document["state_seq"] = ++stateSequence;
    document["led"] = latestState.led;
    document["fan"] = latestState.fan;
    document["mode"] = latestState.autoMode ? "AUTO" : "MANUAL";
    document["settings_version"] = latestState.settingsVersion;
    document["settings_synced"] = latestState.configuredSession == sessionSequence;
    document["climate_ok"] = latestState.climateOk;
    document["light_ok"] = latestState.lightOk;
    document["yellow_status"] = latestState.autoMode ? "on" : "off";
    if (latestResult.session == sessionSequence) {
        document["command_id"] = latestResult.id;
        document["result"] = outcomeName(latestResult.outcome);
    }
    return publishJson(kStateTopic, document);
}

bool publishTelemetry(const Telemetry& sample) {
    JsonDocument document;
    document["device_id"] = kDeviceId;
    document["boot_id"] = bootId;
    document["seq"] = sample.seq;
    document["temperature"] = sample.temperature;
    document["humidity"] = sample.humidity;
    document["light"] = sample.light;
    if (std::isfinite(sample.micDbfs)) document["mic_dbfs"] = sample.micDbfs;
    else document["mic_dbfs"] = nullptr;
    if (sample.timestamp >= kEarliestValidTime) {
        document["timestamp"] = static_cast<uint64_t>(sample.timestamp);
    } else {
        document["timestamp"] = nullptr;
    }
    return publishJson(kTelemetryTopic, document);
}

// ======================== 3. NHẬN & PHÂN TÍCH LỆNH TỪ TOPIC COMMAND ========================
bool validCommandId(const char* id) {
    const size_t size = strlen(id);
    return size > 0 && size < kCommandIdSize &&
        strspn(id, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == size;
}

Action parseAction(const JsonDocument& document, Command& command) {
    const char* type = document["type"] | "";
    if (strcmp(type, "set_actuator") == 0 && document["requested_state"].is<bool>()) {
        command.on = document["requested_state"].as<bool>();
        const char* actuator = document["actuator"] | "";
        if (strcmp(actuator, "led") == 0) {
            return Action::Led;
        }
        if (strcmp(actuator, "fan") == 0) {
            return Action::Fan;
        }
    }
    if (strcmp(type, "apply_settings") != 0 || !document["settings_version"].is<uint32_t>() ||
        !document["temperature_threshold"].is<float>() || !document["light_threshold"].is<float>()) {
        return Action::Invalid;
    }

    const char* mode = document["mode"] | "";
    const bool isAuto = strcmp(mode, "AUTO") == 0;
    const float temperature = document["temperature_threshold"].as<float>();
    const float light = document["light_threshold"].as<float>();
    const uint32_t version = document["settings_version"].as<uint32_t>();
    if ((!isAuto && strcmp(mode, "MANUAL") != 0) || version == 0 ||
        !std::isfinite(temperature) || temperature < -38.0f || temperature > 80.0f ||
        !std::isfinite(light) || light < 0.0f || light > 54512.0f) {
        return Action::Invalid;
    }
    command.autoMode = isAuto;
    command.onlyIfManual = document["only_if_manual"] | false;
    command.preserveMode = document["preserve_mode"] | false;
    command.temperatureThreshold = temperature;
    command.lightThreshold = light;
    command.settingsVersion = version;
    return Action::Settings;
}

void receiveMqtt(char* topic, uint8_t* payload, unsigned length) {
    if (strcmp(topic, kCommandTopic) != 0 || length >= kJsonBufferSize) {
        return;
    }
    JsonDocument document;
    if (deserializeJson(document, reinterpret_cast<const char*>(payload), length) ||
        !document.is<JsonObject>() || !document["expires_uptime_ms"].is<uint64_t>()) {
        return;
    }

    const char* id = document["command_id"] | "";
    const char* targetSession = document["session_id"] | "";
    if (!validCommandId(id) || strcmp(targetSession, sessionId) != 0) {
        return;
    }

    Command command{};
    memcpy(command.id, id, strlen(id) + 1);
    command.session = sessionSequence;
    command.expiresMs = document["expires_uptime_ms"].as<uint64_t>();
    command.action = parseAction(document, command);
    if (xQueueSend(commandQueue, &command, 0) != pdTRUE) {
        Serial.println("MQTT command queue full");
    }
}

// ======================== 4. KẾT NỐI / NGẮT KẾT NỐI MQTT TLS ========================
bool connectBroker() {
    static_cast<void>(mqtt.connected());  // Reset PubSubClient's state if the socket died.
    ++sessionSequence;
    snprintf(sessionId, sizeof(sessionId), "%s-%08lx", bootId, static_cast<unsigned long>(sessionSequence));
    char will[128];
    snprintf(will, sizeof(will), "{\"device_id\":\"%s\",\"session_id\":\"%s\",\"online\":false}",
             kDeviceId, sessionId);
    if (!mqtt.connect(kDeviceId, credentials::kBrokerUser, credentials::kBrokerPassword,
                      kStatusTopic, 1, true, will, true)) {
        Serial.printf("MQTT connect failed (%d)\n", mqtt.state());
        return false;
    }
    if (!mqtt.subscribe(kCommandTopic, 1)) {
        socketClient.stop();
        return false;
    }
    stateSequence = 0;
    connectedSession.store(sessionSequence);
    Serial.printf("MQTT connected, session %s\n", sessionId);
    return true;
}

void closeConnection() {
    if (connectedSession.exchange(0) != 0) {
        // Closing the socket without MQTT DISCONNECT lets the broker send the Will.
        socketClient.stop();
        xQueueReset(commandQueue);
        Serial.println("MQTT disconnected");
    }
}

bool sendUpdates(bool heartbeat) {
    const bool changed = xQueueReceive(stateQueue, &latestState, 0) == pdTRUE;
    Result result{};
    const bool newResult = xQueueReceive(resultQueue, &result, 0) == pdTRUE &&
        result.session == sessionSequence;
    if (newResult) {
        latestResult = result;
        // The application enqueues its state before reporting the command result.
        xQueueReceive(stateQueue, &latestState, 0);
    }
    if ((heartbeat && !publishHeartbeat()) || ((heartbeat || changed || newResult) && !publishState())) {
        return false;
    }
    Telemetry sample{};
    return xQueueReceive(telemetryQueue, &sample, 0) != pdTRUE ||
        sample.session != sessionSequence || publishTelemetry(sample);
}

// ======================== 5. TASK MẠNG NỀN (WI-FI, NTP, RECONNECT MQTT) ========================
void networkTask(void*) {
    snprintf(bootId, sizeof(bootId), "%08lx%08lx",
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
    if (secureBroker) {
        secureSocket.useBuiltinCACertBundle();
        secureSocket.setHandshakeTimeout(8);
    }
    mqtt.setServer(credentials::kBrokerHost, credentials::kBrokerPort);
    mqtt.setCallback(receiveMqtt);
    mqtt.setKeepAlive(10);
    mqtt.setSocketTimeout(3);
    if (!mqtt.setBufferSize(768)) {
        Serial.println("MQTT buffer allocation failed");
        vTaskDelete(nullptr);
        return;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(credentials::kWifiSsid, credentials::kWifiPassword);
    bool wifiWasConnected = false;
    uint64_t nextWifiRetryMs = uptimeMs() + kWifiRetryMs;
    uint64_t nextConnectMs = 0;
    uint64_t nextHeartbeatMs = 0;

    for (;;) {
        if (pauseRequested.load()) {
            closeConnection();
            socketClient.stop();
            pausedState.store(true);
            nextConnectMs = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        pausedState.store(false);
        const uint64_t now = uptimeMs();
        if (WiFi.status() != WL_CONNECTED) {
            closeConnection();
            wifiWasConnected = false;
            nextConnectMs = 0;
            if (now >= nextWifiRetryMs) {
                WiFi.reconnect();
                nextWifiRetryMs = now + kWifiRetryMs;
            }
        } else {
            nextWifiRetryMs = now + kWifiRetryMs;
            if (!wifiWasConnected) {
                wifiWasConnected = true;
                Serial.print("Wi-Fi connected, IP ");
                Serial.println(WiFi.localIP());
                if (credentials::kNtpServer[0] != '\0') {
                    configTime(0, 0, credentials::kNtpServer);
                }
            }
            if (activeSession() == 0 && now >= nextConnectMs &&
                (!secureBroker || time(nullptr) >= kEarliestValidTime)) {
                if (connectBroker()) {
                    nextHeartbeatMs = 0;
                }
                nextConnectMs = uptimeMs() + kRetryMs;
            }
            if (activeSession() != 0) {
                const bool heartbeat = now >= nextHeartbeatMs;
                if (!mqtt.loop() || !sendUpdates(heartbeat)) {
                    closeConnection();
                    nextConnectMs = uptimeMs() + kRetryMs;
                } else if (heartbeat) {
                    nextHeartbeatMs = uptimeMs() + kHeartbeatMs;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

}  // namespace

// ======================== 6. GIAO DIỆN CÔNG KHAI CHO CHƯƠNG TRÌNH CHÍNH ========================
void startNetwork() {
    if (credentials::kWifiSsid[0] == '\0' || credentials::kBrokerHost[0] == '\0' ||
        credentials::kBrokerUser[0] == '\0' || credentials::kBrokerPassword[0] == '\0') {
        Serial.println("MQTT network disabled: Wi-Fi or broker credentials missing");
        return;
    }
    telemetryQueue = xQueueCreate(1, sizeof(Telemetry));
    stateQueue = xQueueCreate(1, sizeof(State));
    commandQueue = xQueueCreate(8, sizeof(Command));
    resultQueue = xQueueCreate(8, sizeof(Result));
    if (!telemetryQueue || !stateQueue || !commandQueue || !resultQueue ||
        xTaskCreate(networkTask, "classroom-net", 10240, nullptr, 1, nullptr) != pdPASS) {
        Serial.println("MQTT task allocation failed");
        QueueHandle_t* queues[] = {&telemetryQueue, &stateQueue, &commandQueue, &resultQueue};
        for (auto* queue : queues) {
            if (*queue) {
                vQueueDelete(*queue);
                *queue = nullptr;
            }
        }
    } else {
        taskRunning.store(true);
    }
}

void pauseNetwork() {
    if (!taskRunning.load()) {
        return;
    }
    pauseRequested.store(true);
    const uint32_t start = millis();
    while (!pausedState.load() && millis() - start < 3000) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void resumeNetwork() {
    pauseRequested.store(false);
}

uint32_t activeSession() {
    return connectedSession.load();
}

uint64_t uptimeMs() {
    return esp_timer_get_time() / 1000;
}

void submitTelemetry(float temperature, float humidity, float light, float micDbfs) {
    const uint32_t seq = ++sampleSequence;
    const uint32_t session = activeSession();
    if (session != 0) {
        const Telemetry sample{session, seq, temperature, humidity, light, micDbfs, time(nullptr)};
        xQueueOverwrite(telemetryQueue, &sample);
    }
}

void submitState(const State& state) {
    if (stateQueue) {
        xQueueOverwrite(stateQueue, &state);
    }
}

bool takeCommand(Command& command) {
    return commandQueue && uxQueueSpacesAvailable(resultQueue) > 0 &&
        xQueueReceive(commandQueue, &command, 0) == pdTRUE;
}

void reportResult(const Command& command, Outcome outcome) {
    Result result{};
    memcpy(result.id, command.id, sizeof(result.id));
    result.session = command.session;
    result.outcome = outcome;
    xQueueSend(resultQueue, &result, 0);
}

}  // namespace classroom
