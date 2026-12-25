#include "app/Esp32Buttons.h"

#include <Arduino.h>

namespace app {

void Esp32Buttons::begin(const PanelConfig& config) {
  pins_ = {config.confirmButtonGpio, config.selectButtonGpio,
           config.menuButtonGpio};
  for (const int pin : pins_) {
    if (pin >= 0) {
      pinMode(pin, INPUT_PULLUP);
    }
  }
}

std::array<bool, 3> Esp32Buttons::poll(std::uint32_t nowMs) {
  std::array<bool, 3> edges{{false, false, false}};
  for (std::size_t i = 0; i < pins_.size(); ++i) {
    if (pins_[i] < 0) {
      continue;
    }
    // Active-low: the other side of every button is GND on the schematic.
    const bool pressed = digitalRead(pins_[i]) == LOW;
    edges[i] = debouncers_[i].update(pressed, nowMs);
  }
  return edges;
}

}  // namespace app
