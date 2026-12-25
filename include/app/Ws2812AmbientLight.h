#pragma once

#include <Adafruit_NeoPixel.h>

#include <cstdint>

#include "app/Protocol.hpp"

namespace app {

// One WS2812B-B on GPIO23. The data line goes through SN74AHCT125D and the
// LED is powered from +5 V; this driver only writes a color and never assumes
// the LED is a sensor or a second light source.
class Ws2812AmbientLight {
 public:
  explicit Ws2812AmbientLight(int dataGpio);
  void begin();
  // Applies ambientPower/color/brightness from DeviceState. No-op when the
  // requested color is unchanged, avoiding gratuitous NeoPixel refreshes.
  void apply(const DeviceState& state);

 private:
  Adafruit_NeoPixel pixel_;
  bool ready_ = false;
  bool hasLast_ = false;
  std::uint32_t lastColor_ = 0;
};

}  // namespace app
