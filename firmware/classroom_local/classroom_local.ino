// ============================================================================
// CHƯƠNG TRÌNH CHÍNH ESP32 - PHÒNG HỌC THÔNG MINH (SMART CLASSROOM IoT)
// - Đọc cảm biến: AHT20 (nhiệt độ, độ ẩm), TEMT6000 (ánh sáng), INMP441 (âm thanh).
// - Điều khiển cục bộ: Joystick + nút nhấn + màn hình OLED SH1106 + điều khiển giọng nói.
// - Điều khiển từ xa: Wi-Fi + MQTT TLS (EMQX Cloud) đồng bộ với Backend trên Render.
// ============================================================================
// Arduino IDE libraries: Adafruit SH110X, Adafruit GFX Library, Adafruit BusIO,
// PubSubClient, and ArduinoJson 7.

#include "aht20_sensor.h"
#include "classroom_mqtt.h"
#include "display_ui.h"
#include "microphone.h"
#include "voice_client.h"
#include <Preferences.h>
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <cmath>
#include <cstring>

// ======================== 1. CẤU HÌNH CHÂN PHẦN CỨNG (GPIO) ========================
// Bus I2C dùng chung cho cảm biến AHT20 (0x38) và màn hình OLED SH1106 (0x3C/0x3D).
// ESP32-WROOM-32 30-pin and expansion board. Use the printed GPIO numbers.
constexpr int kSdaPin = 21;
constexpr int kSclPin = 22;

// Joystick analog (3.3V, dùng kênh ADC1 để không xung đột Wi-Fi) và nút nhấn điều khiển.
// Power the analog joystick from 3.3 V. Both axes use ADC1.
constexpr int kJoystickXPin = 34;
constexpr int kJoystickYPin = 35;
constexpr int kButtonPin = 32;     // External button between GPIO32 and GND.
constexpr int kBootButtonPin = 0;  // On-board BOOT button triggers voice recording.
constexpr int kJoystickLow = 1000;
constexpr int kJoystickHigh = 3000;
constexpr int kCenterLow = 1300;
constexpr int kCenterHigh = 2700;
// Either horizontal direction switches screens. Up reads low on VRy.
constexpr bool kJoystickSwapAxes = false;
constexpr bool kJoystickUpIsHigh = false;
constexpr uint32_t kDebounceMs = 30;

// Cảm biến ánh sáng TEMT6000 (kênh ADC1 - GPIO36/VP).
constexpr int kLightAdcPin = 36;  // VP on the expansion board, ADC1.
constexpr int kLightAdcSamples = 8;
constexpr float kTemt6000ResistorOhms = 10000.0f;
constexpr float kTemt6000TypicalMicroampsPerLux = 0.5f;

// Thiết bị chấp hành: Quạt (GPIO26), Đèn trắng (GPIO25), Đèn vàng báo AUTO (GPIO33).
constexpr int kFanPin = 26;          // Connect to module IN/EN, or to a MOSFET driver.
constexpr bool kFanActiveLow = false;
constexpr int kWhiteLedPin = 25;     // Each LED uses its own series resistor.
constexpr int kYellowLedPin = 33;
constexpr bool kYellowLedActiveLow = false;
// Use a module input compatible with 3.3 V logic and a common GND.
// Hold the driver input at its inactive level in hardware during reset.
// Use a gate pull-down with a low-side N-MOSFET driver.

// Chu kỳ lấy mẫu cảm biến (5 giây) và độ trễ ngưỡng (hysteresis) chống bật/tắt liên tục.
constexpr uint32_t kSampleIntervalMs = 5000;
constexpr uint8_t kInvalidSamplesBeforeOff = 3;
constexpr float kFanHysteresisC = 2.0f;
constexpr float kLampHysteresisLux = 100.0f;

using classroom_display::MenuItem;

// ======================== 2. BIẾN TRẠNG THÁI HỆ THỐNG ========================
bool i2cReady = false;
bool displayReady = false;
bool climatePending = false;
bool showControls = false;
bool screenDirty = true;
bool joystickCentered = false;
MenuItem selectedItem = MenuItem::Mode;
bool rawButtonPressed = false;
bool stableButtonPressed = false;
uint32_t buttonChangedMs = 0;
bool rawBootPressed = false;
bool stableBootPressed = false;
uint32_t bootChangedMs = 0;
uint32_t lastSampleMs = 0;

bool autoMode = false;
bool lampOn = false;
bool fanOn = false;
bool lastVoiceBusy = false;
const char* lastVoiceStatus = nullptr;
float lastMicDbfs = NAN;
float temperatureC = 0.0f;
float humidityPercent = 0.0f;
float lightLux = 0.0f;
float lightMillivolts = 0.0f;
uint8_t invalidClimateSamples = kInvalidSamplesBeforeOff;
uint8_t invalidLightSamples = kInvalidSamplesBeforeOff;
float fanOnThresholdC = 28.0f;
float lampOnThresholdLux = 200.0f;
uint32_t settingsVersion = 0;
uint32_t configuredSession = 0;
bool configuredAutoMode = false;

struct CommandHistoryEntry {
    char id[classroom::kCommandIdSize];
    uint32_t session;
    uint64_t expiresMs;
    classroom::Outcome outcome;
};

CommandHistoryEntry commandHistory[16]{};

// ======================== 3. XUẤT TÍN HIỆU THIẾT BỊ & CẢM BIẾN ÁNH SÁNG ========================
void reportCurrentState() {
    classroom::submitState({lampOn, fanOn, autoMode, invalidClimateSamples == 0,
                            invalidLightSamples == 0, settingsVersion, configuredSession});
}

void applyOutputs() {
    digitalWrite(kYellowLedPin, (autoMode != kYellowLedActiveLow) ? HIGH : LOW);
    digitalWrite(kFanPin, (fanOn != kFanActiveLow) ? HIGH : LOW);
    digitalWrite(kWhiteLedPin, lampOn ? HIGH : LOW);
    screenDirty = true;
    reportCurrentState();
}

// Đọc cảm biến ánh sáng TEMT6000 (trung bình 8 mẫu ADC rồi quy đổi sang lux).
void readLightSensor() {
    uint32_t totalMillivolts = 0;
    for (int sample = 0; sample < kLightAdcSamples; ++sample) {
        totalMillivolts += analogReadMilliVolts(kLightAdcPin);
    }
    const float millivolts = static_cast<float>(totalMillivolts) / kLightAdcSamples;
    if (millivolts <= 3300.0f) {
        // Convert the resistor voltage to photocurrent using the module's load resistor.
        lightMillivolts = millivolts;
        const float microamps = millivolts * 1000.0f / kTemt6000ResistorOhms;
        lightLux = microamps / kTemt6000TypicalMicroampsPerLux;
        invalidLightSamples = 0;
        return;
    }

    if (invalidLightSamples < kInvalidSamplesBeforeOff) {
        ++invalidLightSamples;
    }
}

// ======================== 4. LOGIC ĐIỀU KHIỂN TỰ ĐỘNG (AUTO) ========================
// Trong chế độ AUTO: quạt bật khi > ngưỡng, tắt khi < ngưỡng - 2°C; đèn bật khi < ngưỡng, tắt khi > ngưỡng + 100 lux.
void updateAutomaticControl() {
    if (!autoMode) {
        return;
    }

    if (invalidClimateSamples >= kInvalidSamplesBeforeOff ||
        (invalidClimateSamples == 0 && temperatureC < fanOnThresholdC - kFanHysteresisC)) {
        fanOn = false;
    } else if (invalidClimateSamples == 0 && temperatureC > fanOnThresholdC) {
        fanOn = true;
    }

    if (invalidLightSamples >= kInvalidSamplesBeforeOff ||
        (invalidLightSamples == 0 && lightLux > lampOnThresholdLux + kLampHysteresisLux)) {
        lampOn = false;
    } else if (invalidLightSamples == 0 && lightLux < lampOnThresholdLux) {
        lampOn = true;
    }

    applyOutputs();
}

void setMode(bool automatic) {
    if (automatic && !autoMode) {
        lampOn = false;
        fanOn = false;
    }
    autoMode = automatic;
    if (autoMode) {
        updateAutomaticControl();
    } else {
        applyOutputs();
    }
}

// ======================== 5. XỬ LÝ LỆNH TỪ XA QUA MQTT ========================
// Áp dụng lệnh điều khiển thiết bị (led/fan) hoặc cập nhật ngưỡng/chế độ từ Web (lưu ngưỡng vào Flash NVS).
classroom::Outcome applyRemoteCommand(const classroom::Command& command) {
    using classroom::Action;
    using classroom::Outcome;

    if (command.action == Action::Invalid) {
        return Outcome::Invalid;
    }
    if (command.action == Action::Settings) {
        // A web actuator request must not undo a local switch to AUTO during sync.
        if (command.onlyIfManual && autoMode) {
            return Outcome::AutoMode;
        }
        if (command.settingsVersion < settingsVersion ||
            (command.settingsVersion == settingsVersion &&
             (command.temperatureThreshold != fanOnThresholdC ||
              command.lightThreshold != lampOnThresholdLux || command.autoMode != configuredAutoMode))) {
            return Outcome::StaleSettings;
        }
        if (command.settingsVersion == settingsVersion && configuredSession == command.session) {
            return Outcome::Applied;
        }
        settingsVersion = command.settingsVersion;
        configuredSession = command.session;
        configuredAutoMode = command.autoMode;
        if (fanOnThresholdC != command.temperatureThreshold || lampOnThresholdLux != command.lightThreshold) {
            Preferences prefs;
            const float limits[] = {command.temperatureThreshold, command.lightThreshold};
            if (prefs.begin("classroom", false)) {
                prefs.putBytes("limits", limits, sizeof(limits));
                prefs.end();
            }
        }
        fanOnThresholdC = command.temperatureThreshold;
        lampOnThresholdLux = command.lightThreshold;
        setMode(command.preserveMode ? autoMode : command.autoMode);
        return Outcome::Applied;
    }

    if (configuredSession != command.session) {
        return Outcome::ConfigRequired;
    }
    if (autoMode) {
        return Outcome::AutoMode;
    }
    if (command.action == Action::Led) {
        lampOn = command.on;
    } else {
        fanOn = command.on;
    }
    applyOutputs();
    return Outcome::Applied;
}

void handleRemoteCommand() {
    using classroom::Outcome;
    classroom::Command command{};
    if (!classroom::takeCommand(command) || command.session != classroom::activeSession()) {
        return;
    }

    const uint64_t now = classroom::uptimeMs();
    CommandHistoryEntry* available = nullptr;
    for (auto& entry : commandHistory) {
        if (entry.session == command.session && strcmp(entry.id, command.id) == 0) {
            classroom::reportResult(command, entry.outcome);
            return;
        }
        if (!available && (entry.session != command.session || entry.expiresMs <= now)) {
            available = &entry;
        }
    }
    if (command.expiresMs <= now || command.expiresMs - now > classroom::kCommandTtlMs) {
        classroom::reportResult(command, Outcome::Expired);
        return;
    }
    if (!available) {
        classroom::reportResult(command, Outcome::Busy);
        return;
    }

    const Outcome outcome = applyRemoteCommand(command);
    memcpy(available->id, command.id, sizeof(available->id));
    available->session = command.session;
    available->expiresMs = command.expiresMs;
    available->outcome = outcome;
    classroom::reportResult(command, outcome);
}

// ======================== 6. XỬ LÝ JOYSTICK, NÚT NHẤN & GIỌNG NÓI ========================
void showControlMenu(bool visible) {
    if (showControls == visible) {
        return;
    }
    showControls = visible;
    if (visible) {
        selectedItem = MenuItem::Mode;
    }
    screenDirty = true;
}

void readJoystick() {
    const int rawX = analogRead(kJoystickXPin);
    const int rawY = analogRead(kJoystickYPin);
    const int horizontal = kJoystickSwapAxes ? rawY : rawX;
    const int vertical = kJoystickSwapAxes ? rawX : rawY;
    if (horizontal >= kCenterLow && horizontal <= kCenterHigh &&
        vertical >= kCenterLow && vertical <= kCenterHigh) {
        joystickCentered = true;
        return;
    }
    if (!joystickCentered) {
        return;
    }

    // Accept one movement until both axes return to their center range.
    if (horizontal < kJoystickLow || horizontal > kJoystickHigh) {
        showControlMenu(!showControls);
    } else if (showControls && (vertical < kJoystickLow || vertical > kJoystickHigh)) {
        constexpr int itemCount = classroom_display::kMenuItemCount;
        const bool moveUp = (vertical > kJoystickHigh) == kJoystickUpIsHigh;
        const int step = moveUp ? -1 : 1;
        selectedItem = static_cast<MenuItem>((static_cast<int>(selectedItem) + step + itemCount) % itemCount);
        screenDirty = true;
    } else {
        return;
    }
    joystickCentered = false;
}

void requestVoice(uint32_t pressedMs) {
    if (autoMode && !voice_client::isBusy()) {
        voice_client::showStatus("NEED MANUAL");
    } else {
        voice_client::trigger(pressedMs);
    }
    screenDirty = true;
}

void readButton(uint32_t now) {
    const bool pressed = digitalRead(kButtonPin) == LOW;
    if (pressed != rawButtonPressed) {
        rawButtonPressed = pressed;
        buttonChangedMs = now;
    }
    if (rawButtonPressed == stableButtonPressed || now - buttonChangedMs < kDebounceMs) {
        return;
    }
    stableButtonPressed = rawButtonPressed;
    if (!stableButtonPressed) {
        return;
    }
    if (!showControls) {
        showControlMenu(true);
        return;
    }

    switch (selectedItem) {
        case MenuItem::Mode:
            setMode(!autoMode);
            return;
        case MenuItem::Lamp:
            if (autoMode) {
                return;
            }
            lampOn = !lampOn;
            break;
        case MenuItem::Voice:
            requestVoice(buttonChangedMs);
            return;
        case MenuItem::Fan:
            if (autoMode) {
                return;
            }
            fanOn = !fanOn;
            break;
    }
    applyOutputs();
}

// ======================== 7. THU MẪU CẢM BIẾN ĐỊNH KỲ (5 GIÂY/LẦN) ========================
void logReadings() {
    if (invalidClimateSamples == 0) {
        Serial.printf("AHT20: %.1f C, %.1f %%RH", temperatureC, humidityPercent);
    } else {
        Serial.print(F("AHT20 at 0x38: invalid or unavailable"));
    }
    if (invalidLightSamples == 0) {
        Serial.printf(" | TEMT6000: %.0f mV, ~%.1f lx\n", lightMillivolts, lightLux);
    } else {
        Serial.println(F(" | TEMT6000: voltage out of range"));
    }
}

void finishSensorSample(bool climateValid) {
    if (climateValid) {
        invalidClimateSamples = 0;
    } else if (invalidClimateSamples < kInvalidSamplesBeforeOff) {
        ++invalidClimateSamples;
    }

    readLightSensor();
    lastMicDbfs = microphone::takePeakDbfs();
    updateAutomaticControl();
    logReadings();
    const float micDbfs = lastMicDbfs;
    if (std::isfinite(micDbfs)) Serial.printf("Mic: %.1f dBFS\n", micDbfs);
    else Serial.println("Mic: no signal");
    reportCurrentState();
    if (invalidClimateSamples == 0 && invalidLightSamples == 0) {
        classroom::submitTelemetry(temperatureC, humidityPercent, lightLux, micDbfs);
    }
    screenDirty = true;
}

void sampleSensors(uint32_t now) {
    if (climatePending) {
        const auto result = classroom_aht20::pollMeasurement(temperatureC, humidityPercent);
        if (result != classroom_aht20::ReadResult::Waiting) {
            climatePending = false;
            finishSensorSample(result == classroom_aht20::ReadResult::Ready);
        }
        return;
    }

    if (now - lastSampleMs < kSampleIntervalMs) {
        return;
    }
    lastSampleMs = now;
    climatePending = i2cReady && classroom_aht20::startMeasurement();
    if (!climatePending) {
        finishSensorSample(false);
    }
}

// ======================== 8. KHỞI TẠO HỆ THỐNG (SETUP) ========================
// Khởi tạo GPIO, bus I2C (OLED + AHT20), mic I2S, khôi phục ngưỡng từ Flash và bật task Wi-Fi/MQTT.
void setup() {
    Serial.begin(115200);

    // Set the fan's inactive level before enabling output on its GPIO.
    gpio_set_level(static_cast<gpio_num_t>(kFanPin), kFanActiveLow ? 1 : 0);
    pinMode(kFanPin, OUTPUT);
    pinMode(kWhiteLedPin, OUTPUT);
    pinMode(kYellowLedPin, OUTPUT);
    applyOutputs();

    pinMode(kButtonPin, INPUT_PULLUP);
    pinMode(kBootButtonPin, INPUT_PULLUP);
    rawButtonPressed = digitalRead(kButtonPin) == LOW;
    stableButtonPressed = rawButtonPressed;
    rawBootPressed = digitalRead(kBootButtonPin) == LOW;
    stableBootPressed = rawBootPressed;
    analogReadResolution(12);
    analogSetPinAttenuation(kLightAdcPin, ADC_11db);

    i2cReady = Wire.begin(kSdaPin, kSclPin, 100000);
    if (i2cReady) {
        displayReady = classroom_display::begin();
    }
    if (!displayReady) {
        Serial.println(F("OLED unavailable at 0x3C/0x3D; local controls are disabled"));
    }

    lastSampleMs = millis();
    microphone::begin();
    Preferences prefs;
    float limits[2];
    if (prefs.begin("classroom", false)) {
        if (prefs.isKey("limits") && prefs.getBytes("limits", limits, sizeof(limits)) == sizeof(limits)
            && limits[0] >= -38 && limits[0] <= 80 && limits[1] >= 0 && limits[1] <= 54512) {
            fanOnThresholdC = limits[0];
            lampOnThresholdLux = limits[1];
        }
        prefs.end();
    }
    classroom::startNetwork();
    reportCurrentState();
}

// ======================== 9. VÒNG LẶP CHÍNH (LOOP) ========================
// Đọc cảm biến định kỳ, xử lý joystick/nút nhấn, nhận lệnh MQTT/giọng nói và cập nhật màn hình OLED.
void loop() {
    const uint32_t now = millis();
    sampleSensors(now);

    if (displayReady) {
        readJoystick();
        readButton(now);
    }
    const bool bootPressed = digitalRead(kBootButtonPin) == LOW;
    if (bootPressed != rawBootPressed) {
        rawBootPressed = bootPressed;
        bootChangedMs = now;
    }
    if (rawBootPressed != stableBootPressed && now - bootChangedMs >= kDebounceMs) {
        stableBootPressed = rawBootPressed;
        if (stableBootPressed) {
            requestVoice(bootChangedMs);
        }
    }
    handleRemoteCommand();
    voice_client::Action voiceAction{};
    if (voice_client::takeAction(voiceAction)) {
        if (autoMode) {
            // Mode changed while the request was in flight: do not override AUTO.
            voice_client::showStatus("NEED MANUAL");
        } else {
            if (voiceAction.isFan) fanOn = voiceAction.on;
            else lampOn = voiceAction.on;
            applyOutputs();
            const uint32_t elapsedMs = millis() - voiceAction.startedMs;
            static char result[26];
            snprintf(result, sizeof(result), "%s %s  %u MS", voiceAction.isFan ? "FAN" : "LED",
                     voiceAction.on ? "ON" : "OFF", elapsedMs);
            voice_client::showStatus(result);
            Serial.printf("Voice: applied in %u ms\n", elapsedMs);
        }
    }
    const bool voiceBusy = voice_client::isBusy();
    if (voiceBusy != lastVoiceBusy) {
        lastVoiceBusy = voiceBusy;
        screenDirty = true;
    }
    const char* voiceStatus = voice_client::statusText();
    if (voiceStatus != lastVoiceStatus) {
        lastVoiceStatus = voiceStatus;
        screenDirty = true;
    }
    if (displayReady && screenDirty) {
        classroom_display::drawScreen({showControls, selectedItem, autoMode, lampOn, fanOn,
                                       voiceBusy, invalidClimateSamples == 0, temperatureC, humidityPercent, voiceStatus});
        screenDirty = false;
    }
    delay(5);
}
