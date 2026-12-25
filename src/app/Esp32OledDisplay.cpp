#include "app/Esp32OledDisplay.h"

#include <Arduino.h>

#include <cstdio>

namespace app {
namespace {

constexpr std::uint8_t kOledWidth = 128;
constexpr std::uint8_t kOledHeight = 64;
constexpr std::uint8_t kOledLineHeight = 8;
constexpr std::uint8_t kOledPrimaryAddress = 0x3C;
constexpr std::uint8_t kOledAlternateAddress = 0x3D;

}  // namespace

Esp32OledDisplay::Esp32OledDisplay()
    : display_(kOledWidth, kOledHeight, &Wire, -1) {}

bool Esp32OledDisplay::begin(const SensorConfig& sensors) {
  Wire.begin(sensors.i2cSdaGpio, sensors.i2cSclGpio,
             sensors.i2cClockHz);
  Wire.setTimeOut(50);
  const std::uint8_t addresses[2] = {kOledPrimaryAddress,
                                      kOledAlternateAddress};
  for (const std::uint8_t address : addresses) {
    // The bus is initialized above with the pinned 21/22 pins and 100 kHz.
    if (display_.begin(SSD1306_SWITCHCAPVCC, address, true, false)) {
      ready_ = true;
      display_.cp437(true);
      display_.setTextSize(1);
      display_.setTextColor(SSD1306_WHITE);
      display_.setTextWrap(false);
      display_.clearDisplay();
      display_.display();
      hasLastLines_ = false;
      Serial.printf("[panel] SSD1306 ready at 0x%02X (128x64, I2C)\n",
                    static_cast<unsigned>(address));
      return true;
    }
  }
  Serial.println("[panel] SSD1306 not found at 0x3C/0x3D; display disabled");
  return false;
}

void Esp32OledDisplay::showLines(
    const std::array<std::string, kLocalPageLineCount>& lines) {
  if (!ready_) {
    return;
  }
  if (hasLastLines_ && lines == lastLines_) {
    return;
  }
  display_.clearDisplay();
  display_.setTextSize(1);
  display_.setTextColor(SSD1306_WHITE);
  display_.cp437(true);
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].empty()) {
      continue;
    }
    display_.setCursor(0, static_cast<std::int16_t>(i * kOledLineHeight));
    display_.print(lines[i].c_str());
  }
  display_.display();
  lastLines_ = lines;
  hasLastLines_ = true;
}

}  // namespace app
