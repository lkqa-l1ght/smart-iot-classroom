#pragma once
#include <stddef.h>
#include <stdint.h>

namespace microphone {
constexpr size_t kRecordingRate = 8000;
void begin();
// Loudest 100 ms RMS window since the previous call. NaN if unavailable.
float takePeakDbfs();
// Non-blocking: the mic task fills `samples` with mono 16-bit PCM at 8 kHz.
bool startRecording(int16_t* samples, size_t count);
bool isRecording();
// Normalizes only the captured samples. Returns zero on failure.
size_t finishRecording(int& level);
}
