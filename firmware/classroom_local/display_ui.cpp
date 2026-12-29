// ============================================================================
// MODULE GIAO DIỆN MÀN HÌNH OLED SH1106 (128x64, I2C 0x3C / 0x3D)
// - Màn hình Home (Overview): Nhiệt độ, Độ ẩm, Chế độ (AUTO/MANUAL), Trạng thái Đèn & Quạt.
// - Màn hình Điều khiển (Local Control): Menu chọn MODE, WHITE LED, FAN, VOICE và dòng trạng thái.
// ============================================================================
#include "display_ui.h"

#include "display_assets.h"

#include <Adafruit_SH110X.h>
#include <Wire.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace classroom_display {
namespace {

// ======================== 1. CẤU HÌNH BỐ CỤC & HÀM VẼ CHỮ / SỐ ========================
constexpr int kWidth = 128;
constexpr int kHeight = 64;
constexpr int kBodyY = 12;
constexpr int kFooterY = 55;
constexpr int kMenuRowHeight = 10;
constexpr int kHalfWidth = kWidth / 2;
constexpr int kTempCenterX = 31;
constexpr int kHumidityCenterX = 96;
constexpr int kValueCenterY = 25;
constexpr int kStatusDividerY = 44;
constexpr int kDividerDashSize = 2;
constexpr int kDividerDashPitch = 6;
constexpr int kDigitGap = 2;
constexpr int kDigitScale = 3;
constexpr int kSmallTextAdvance = assets::kSmallGlyphWidth + 1;
constexpr uint8_t kDisplayAddresses[] = {0x3C, 0x3D};

Adafruit_SH1106G display(kWidth, kHeight, &Wire, -1);

int glyphIndex(char character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    return assets::kMinusGlyph;
}

int numberWidth(const char* value) {
    int width = 0;
    for (const char* character = value; *character; ++character) {
        width += assets::kGlyphWidths[glyphIndex(*character)] * kDigitScale + kDigitGap;
    }
    return width - kDigitGap;
}

void drawPixelReading(int centerX, const char* label, const uint8_t* unit, int unitWidth) {
    const int y = kValueCenterY - (assets::kDigitRows * kDigitScale) / 2;
    const int labelWidth = numberWidth(label);
    int x = centerX - labelWidth / 2;
    display.drawBitmap(x + labelWidth + 2, y - 1, unit, unitWidth, assets::kUnitHeight, SH110X_WHITE);

    for (const char* character = label; *character; ++character) {
        const int glyph = glyphIndex(*character);
        const int glyphWidth = assets::kGlyphWidths[glyph];
        for (int row = 0; row < assets::kDigitRows; ++row) {
            const uint8_t pixels = pgm_read_byte(&assets::kNumericGlyphs[glyph][row]);
            for (int column = 0; column < glyphWidth; ++column) {
                if ((pixels & (0x80u >> column)) != 0) {
                    display.fillRect(x + column * kDigitScale, y + row * kDigitScale,
                                     kDigitScale, kDigitScale, SH110X_WHITE);
                }
            }
        }
        x += glyphWidth * kDigitScale + kDigitGap;
    }
}

int smallTextWidth(const char* text) {
    return static_cast<int>(std::strlen(text)) * kSmallTextAdvance - 1;
}

void drawSmallText(int x, int y, const char* text, uint16_t color = SH110X_WHITE) {
    for (const char* character = text; *character; ++character) {
        const char* glyph = std::strchr(assets::kSmallCharacters, *character);
        if (glyph) {
            display.drawBitmap(x, y, assets::kSmallGlyphs[glyph - assets::kSmallCharacters],
                               assets::kSmallGlyphWidth, assets::kSmallGlyphHeight, color);
        }
        x += kSmallTextAdvance;
    }
}

void drawHeading(int centerX, const uint8_t* icon, const char* title) {
    constexpr int kIconGap = 3;
    const int width = assets::kIconSize + kIconGap + smallTextWidth(title);
    const int x = centerX - width / 2;
    display.drawBitmap(x, 2, icon, assets::kIconSize, assets::kIconSize, SH110X_WHITE);
    drawSmallText(x + assets::kIconSize + kIconGap, 3, title);
}

// ======================== 2. MÀN HÌNH HOME (CẢM BIẾN & TRẠNG THÁI CHUNG) ========================
void drawOverviewStatus(const ScreenState& state) {
    constexpr int kModeStatusY = 48;
    constexpr int kDeviceStatusY = 56;
    char status[28];
    if (state.voiceStatus) {
        std::snprintf(status, sizeof(status), "%s", state.voiceStatus);
    } else {
        std::snprintf(status, sizeof(status), "MODE: %s", state.autoMode ? "AUTO" : "MANUAL");
    }
    drawSmallText((kWidth - smallTextWidth(status)) / 2, kModeStatusY, status);
    std::snprintf(status, sizeof(status), "WHITE: %s  FAN: %s",
                  state.lampOn ? "ON" : "OFF", state.fanOn ? "ON" : "OFF");
    drawSmallText((kWidth - smallTextWidth(status)) / 2, kDeviceStatusY, status);
}

void drawOverview(const ScreenState& state) {
    char temperature[12] = "--";
    char humidity[12] = "--";
    if (state.climateOk) {
        std::snprintf(temperature, sizeof(temperature), "%ld", std::lround(state.temperatureC));
        std::snprintf(humidity, sizeof(humidity), "%ld", std::lround(state.humidityPercent));
    }

    for (int y = 12; y <= 36; y += kDividerDashPitch) {
        display.drawFastVLine(kHalfWidth - 1, y, kDividerDashSize, SH110X_WHITE);
    }
    for (int x = 15; x <= kWidth - 17; x += kDividerDashPitch) {
        display.drawFastHLine(x, kStatusDividerY, kDividerDashSize, SH110X_WHITE);
    }

    drawHeading(kTempCenterX, assets::kTemperatureIcon, "TEMP");
    drawHeading(kHumidityCenterX, assets::kHumidityIcon, "HUMID");
    drawPixelReading(kTempCenterX, temperature, assets::kCelsiusUnit, assets::kCelsiusWidth);
    drawPixelReading(kHumidityCenterX, humidity, assets::kPercentUnit, assets::kPercentWidth);

    drawOverviewStatus(state);
}

// ======================== 3. MÀN HÌNH ĐIỀU KHIỂN (MENU JOYSTICK) ========================
void drawMenuRow(int y, bool selected, const char* label, const char* value) {
    if (selected) {
        display.fillRect(0, y, kWidth, kMenuRowHeight, SH110X_WHITE);
    }
    char text[24];
    std::snprintf(text, sizeof(text), "%s: %s", label, value);
    drawSmallText(2, y + (kMenuRowHeight - assets::kSmallGlyphHeight) / 2,
                  text, selected ? SH110X_BLACK : SH110X_WHITE);
}

void drawControls(const ScreenState& state) {
    drawSmallText(2, 2, "LOCAL CONTROL");
    drawMenuRow(kBodyY, state.selectedItem == MenuItem::Mode, "MODE", state.autoMode ? "AUTO" : "MANUAL");
    drawMenuRow(kBodyY + kMenuRowHeight, state.selectedItem == MenuItem::Lamp, "WHITE LED", state.lampOn ? "ON" : "OFF");
    drawMenuRow(kBodyY + 2 * kMenuRowHeight, state.selectedItem == MenuItem::Fan, "FAN", state.fanOn ? "ON" : "OFF");
    drawMenuRow(kBodyY + 3 * kMenuRowHeight, state.selectedItem == MenuItem::Voice,
                "VOICE", state.voiceBusy ? "BUSY" : "READY");
    drawSmallText(2, kFooterY, state.voiceStatus ? state.voiceStatus
        : state.selectedItem == MenuItem::Voice
        ? "L OR R: BACK | OK: RUN"
        : state.autoMode && state.selectedItem != MenuItem::Mode
          ? "SWITCH TO MANUAL" : "L OR R: BACK | OK: SET");
}

}  // namespace

// ======================== 4. KHỞI TẠO OLED & CẬP NHẬT KHUNG HÌNH ========================
bool begin() {
    for (const uint8_t address : kDisplayAddresses) {
        Wire.beginTransmission(address);
        if (Wire.endTransmission() != 0 || !display.begin(address, false)) {
            continue;
        }

        Serial.printf("OLED SH1106 initialized at 0x%02X\n", static_cast<unsigned>(address));
        return true;
    }
    return false;
}

void drawScreen(const ScreenState& state) {
    display.clearDisplay();
    if (state.showControls) {
        drawControls(state);
    } else {
        drawOverview(state);
    }
    display.display();
}

}  // namespace classroom_display
