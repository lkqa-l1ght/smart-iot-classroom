#pragma once

#include <Arduino.h>

namespace classroom_display {
namespace assets {

constexpr int kIconSize = 8;

// Monochrome 8x8 bitmaps. Each byte is one row, starting at the leftmost bit.
const uint8_t kTemperatureIcon[] PROGMEM = {
    0b00011000,
    0b00100100,
    0b00100100,
    0b00101100,
    0b00101100,
    0b01011010,
    0b01011010,
    0b00111100,
};

const uint8_t kHumidityIcon[] PROGMEM = {
    0b00011000,
    0b00011000,
    0b00100100,
    0b01000010,
    0b01001010,
    0b01011010,
    0b00111100,
    0b00000000,
};

constexpr int kDigitRows = 7;
constexpr int kMinusGlyph = 10;
constexpr uint8_t kGlyphWidths[] = {5, 4, 5, 5, 5, 5, 5, 5, 5, 5, 3};

// Rounded pixel digits 0-9 and minus. Bit 7 is the left edge.
const uint8_t kNumericGlyphs[][kDigitRows] PROGMEM = {
    {0b01110000, 0b11011000, 0b11011000, 0b11011000, 0b11011000, 0b11011000, 0b01110000},  // 0
    {0b01100000, 0b11100000, 0b01100000, 0b01100000, 0b01100000, 0b01100000, 0b11110000},  // 1
    {0b01110000, 0b11011000, 0b00011000, 0b00110000, 0b01100000, 0b11000000, 0b11111000},  // 2
    {0b11110000, 0b00011000, 0b00011000, 0b01110000, 0b00011000, 0b00011000, 0b11110000},  // 3
    {0b00011000, 0b00111000, 0b01111000, 0b11011000, 0b11111000, 0b00011000, 0b00011000},  // 4
    {0b11111000, 0b11000000, 0b11000000, 0b11110000, 0b00011000, 0b11011000, 0b01110000},  // 5
    {0b00110000, 0b01100000, 0b11000000, 0b11110000, 0b11011000, 0b11011000, 0b01110000},  // 6
    {0b11111000, 0b00011000, 0b00110000, 0b00110000, 0b01100000, 0b01100000, 0b01100000},  // 7
    {0b01110000, 0b11011000, 0b11011000, 0b01110000, 0b11011000, 0b11011000, 0b01110000},  // 8
    {0b01110000, 0b11011000, 0b11011000, 0b01111000, 0b00011000, 0b00110000, 0b01100000},  // 9
    {0b00000000, 0b00000000, 0b00000000, 0b11100000, 0b11100000, 0b00000000, 0b00000000},  // -
};

constexpr int kUnitHeight = 5;
constexpr int kCelsiusWidth = 8;
constexpr int kPercentWidth = 5;

const uint8_t kCelsiusUnit[kUnitHeight] PROGMEM = {
    0b01000111,
    0b10101000,
    0b01001000,
    0b00001000,
    0b00000111,
};

const uint8_t kPercentUnit[kUnitHeight] PROGMEM = {
    0b11001000,
    0b11010000,
    0b00100000,
    0b01011000,
    0b10011000,
};

constexpr int kSmallGlyphWidth = 4;
constexpr int kSmallGlyphHeight = 5;
constexpr char kSmallCharacters[] = "ABCDEFHIKLMNOPRSTUVWY:|0123456789";
const uint8_t kSmallGlyphs[][kSmallGlyphHeight] PROGMEM = {
    {0x60, 0x90, 0xF0, 0x90, 0x90},  // A
    {0xE0, 0x90, 0xE0, 0x90, 0xE0},  // B
    {0x70, 0x80, 0x80, 0x80, 0x70},  // C
    {0xE0, 0x90, 0x90, 0x90, 0xE0},  // D
    {0xF0, 0x80, 0xE0, 0x80, 0xF0},  // E
    {0xF0, 0x80, 0xE0, 0x80, 0x80},  // F
    {0x90, 0x90, 0xF0, 0x90, 0x90},  // H
    {0xE0, 0x40, 0x40, 0x40, 0xE0},  // I
    {0x90, 0xA0, 0xC0, 0xA0, 0x90},  // K
    {0x80, 0x80, 0x80, 0x80, 0xF0},  // L
    {0x90, 0xF0, 0xF0, 0x90, 0x90},  // M
    {0x90, 0xD0, 0xB0, 0x90, 0x90},  // N
    {0x60, 0x90, 0x90, 0x90, 0x60},  // O
    {0xE0, 0x90, 0xE0, 0x80, 0x80},  // P
    {0xE0, 0x90, 0xE0, 0xA0, 0x90},  // R
    {0x70, 0x80, 0x60, 0x10, 0xE0},  // S
    {0xF0, 0x60, 0x60, 0x60, 0x60},  // T
    {0x90, 0x90, 0x90, 0x90, 0x60},  // U
    {0x90, 0x90, 0x90, 0x60, 0x40},  // V
    {0x90, 0x90, 0xB0, 0xF0, 0x60},  // W
    {0x90, 0x90, 0x60, 0x40, 0x40},  // Y
    {0x00, 0x40, 0x00, 0x40, 0x00},  // :
    {0x20, 0x20, 0x20, 0x20, 0x20},  // |
    {0x60, 0x90, 0x90, 0x90, 0x60},  // 0
    {0x20, 0x60, 0x20, 0x20, 0x70},  // 1
    {0xE0, 0x10, 0x60, 0x80, 0xF0},  // 2
    {0xE0, 0x10, 0x60, 0x10, 0xE0},  // 3
    {0x90, 0x90, 0xF0, 0x10, 0x10},  // 4
    {0xF0, 0x80, 0xE0, 0x10, 0xE0},  // 5
    {0x70, 0x80, 0xE0, 0x90, 0x60},  // 6
    {0xF0, 0x10, 0x20, 0x40, 0x40},  // 7
    {0x60, 0x90, 0x60, 0x90, 0x60},  // 8
    {0x60, 0x90, 0x70, 0x10, 0xE0},  // 9
};
static_assert(sizeof(kSmallGlyphs) / sizeof(kSmallGlyphs[0]) == sizeof(kSmallCharacters) - 1,
              "Small font must have one glyph per character");

}  // namespace assets
}  // namespace classroom_display
