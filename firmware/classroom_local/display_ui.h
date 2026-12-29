#pragma once

namespace classroom_display {

enum class MenuItem { Mode, Lamp, Fan, Voice };
constexpr int kMenuItemCount = static_cast<int>(MenuItem::Voice) + 1;

struct ScreenState {
    bool showControls;
    MenuItem selectedItem;
    bool autoMode;
    bool lampOn;
    bool fanOn;
    bool voiceBusy;
    bool climateOk;
    float temperatureC;
    float humidityPercent;
    const char* voiceStatus;  // nullptr when there is nothing to report.
};

// The sketch initializes the shared Wire bus before probing 0x3C and 0x3D.
bool begin();
void drawScreen(const ScreenState& state);

}  // namespace classroom_display
