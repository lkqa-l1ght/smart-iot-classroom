#pragma once
#include <stdint.h>

namespace voice_client {
struct Action {
    bool isFan;
    bool on;
    uint32_t startedMs;
};

void trigger(uint32_t pressedMs);
bool isBusy();
bool takeAction(Action& action);
// Short OLED message, or nullptr. The supplied text must outlive the status.
const char* statusText();
void showStatus(const char* text);
}
