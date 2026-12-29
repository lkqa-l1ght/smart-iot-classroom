#pragma once
#include <stddef.h>
#include <stdint.h>

namespace microphone {
constexpr size_t kRecordingRate = 16000;
void begin();
// Loudest 100 ms RMS window since the previous call. NaN if unavailable.
float takePeakDbfs();
// Non-blocking: the mic task fills `buffer` with mono 8-bit G.711 mu-law at 16 kHz.
bool startRecording(uint8_t* buffer, size_t maxBytes);
bool isRecording();
// Trims excess leading/trailing silence in-place. Returns byte count (0 on failure).
size_t finishRecording(int& level);
}
