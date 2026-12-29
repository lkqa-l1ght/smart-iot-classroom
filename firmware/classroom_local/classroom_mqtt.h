#pragma once


#include <stdint.h>

namespace classroom {

constexpr unsigned kCommandIdSize = 37;
constexpr uint32_t kCommandTtlMs = 8000;

enum class Action : uint8_t { Invalid, Settings, Led, Fan };
enum class Outcome : uint8_t { Applied, Expired, Invalid, ConfigRequired, AutoMode, StaleSettings, Busy };

struct Command {
    char id[kCommandIdSize];
    uint32_t session;
    uint64_t expiresMs;
    Action action;
    bool on;
    bool autoMode;
    bool onlyIfManual;
    bool preserveMode;
    uint32_t settingsVersion;
    float temperatureThreshold;
    float lightThreshold;
};

struct State {
    bool led;
    bool fan;
    bool autoMode;
    bool climateOk;
    bool lightOk;
    uint32_t settingsVersion;
    uint32_t configuredSession;
};

void startNetwork();
void pauseNetwork();
void resumeNetwork();
uint32_t activeSession();
uint64_t uptimeMs();
void submitTelemetry(float temperature, float humidity, float light, float micDbfs);
void submitState(const State& state);
bool takeCommand(Command& command);
void reportResult(const Command& command, Outcome outcome);

}  // namespace classroom
