#pragma once

namespace classroom_aht20 {

enum class ReadResult { Waiting, Ready, Failed };

// Uses the I2C bus already initialized by the sketch.
bool startMeasurement();
ReadResult pollMeasurement(float& temperatureC, float& humidityPercent);

}  // namespace classroom_aht20
