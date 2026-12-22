#pragma once

#include <cstddef>
#include <cstdint>

#include "app/AppConfig.h"
#include "app/SensorMath.hpp"
#include "app/Telemetry.hpp"

namespace app {

// Non-blocking-ish sensor sample driver for the Phase 3 I2C bus and the
// LD2410C OUT pin. begin() scans/probes and triggers; poll() reads the sample
// after ~90 ms. A missing or bad sensor only invalidates its own metric(s).
class SensorHub {
 public:
  void begin(const SensorConfig& config);

  // Starts one sample. Returns false only when a previous sample is pending.
  bool startSample(uint32_t nowMs);
  // Returns true once the pending sample has been collected into `out`.
  bool poll(uint32_t nowMs, SensorSnapshot& out);
  bool samplePending() const { return pending_; }
  void cancelSample() { pending_ = false; }

 private:
  bool writeBytes(uint8_t address, const uint8_t* data, size_t length);
  bool writeByte(uint8_t address, uint8_t reg, uint8_t value);
  bool readRegisters(uint8_t address, uint8_t reg, uint8_t* data, size_t length);
  bool readBytes(uint8_t address, uint8_t* data, size_t length);
  bool probe(uint8_t address);
  bool initAht20();
  bool initBh1750();
  bool initBmp280();

  SensorConfig config_{};
  bool busReady_ = false;
  bool ahtReady_ = false;
  bool bhReady_ = false;
  bool bmpReady_ = false;
  uint8_t bmpAddress_ = 0;
  Bmp280Calibration bmpCalibration_{};
  SensorSnapshot snapshot_{};
  bool pending_ = false;
  uint32_t readyAtMs_ = 0;
};

}  // namespace app
