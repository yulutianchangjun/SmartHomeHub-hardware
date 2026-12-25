#include "app/Ws2812AmbientLight.h"

#include <Arduino.h>

namespace app {

Ws2812AmbientLight::Ws2812AmbientLight(int dataGpio)
    : pixel_(1, static_cast<std::uint16_t>(dataGpio),
             NEO_GRB + NEO_KHZ800) {}

void Ws2812AmbientLight::begin() {
  pixel_.begin();
  pixel_.setBrightness(255);
  pixel_.clear();
  pixel_.show();
  ready_ = true;
  hasLast_ = false;
  Serial.printf("[panel] WS2812B ready on GPIO%d (single pixel, GRB)\n",
                static_cast<int>(pixel_.getPin()));
}

void Ws2812AmbientLight::apply(const DeviceState& state) {
  if (!ready_) {
    return;
  }
  int red = 0;
  int green = 0;
  int blue = 0;
  if (state.ambientPower) {
    const int brightness = state.ambientBrightness;
    red = (state.ambientRed * brightness + 50) / 100;
    green = (state.ambientGreen * brightness + 50) / 100;
    blue = (state.ambientBlue * brightness + 50) / 100;
  }
  const std::uint32_t color =
      pixel_.Color(static_cast<std::uint8_t>(red),
                   static_cast<std::uint8_t>(green),
                   static_cast<std::uint8_t>(blue));
  if (hasLast_ && color == lastColor_) {
    return;
  }
  pixel_.setPixelColor(0, color);
  pixel_.show();
  lastColor_ = color;
  hasLast_ = true;
}

}  // namespace app
