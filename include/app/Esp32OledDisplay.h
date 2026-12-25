#pragma once

#include <Adafruit_SSD1306.h>
#include <Wire.h>

#include <array>
#include <cstdint>
#include <string>

#include "app/AppConfig.h"
#include "app/LocalControl.hpp"

namespace app {

// 0.96" 128x64 SSD1306 on the shared I2C bus (SDA=GPIO21, SCL=GPIO22).
// A missing panel never blocks the rest of the application: ready() stays
// false and showLines() becomes a no-op.
class Esp32OledDisplay {
 public:
  Esp32OledDisplay();

  bool begin(const SensorConfig& sensors);
  bool ready() const { return ready_; }
  void showLines(const std::array<std::string, kLocalPageLineCount>& lines);

 private:
  Adafruit_SSD1306 display_;
  bool ready_ = false;
  bool hasLastLines_ = false;
  std::array<std::string, kLocalPageLineCount> lastLines_{};
};

}  // namespace app
