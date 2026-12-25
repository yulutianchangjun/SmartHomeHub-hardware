#pragma once

#include <array>
#include <cstdint>

#include "app/AppConfig.h"
#include "app/LocalControl.hpp"

namespace app {

// Three active-low momentary buttons to GND: B1=GPIO32 (confirm),
// B2=GPIO33 (select), B3=GPIO12 (menu). GPIO12 is used strictly as an
// INPUT_PULLUP input (it is a boot strapping pin, never driven as an output).
class Esp32Buttons {
 public:
  void begin(const PanelConfig& config);
  // Returns one edge flag per button for this poll. Debouncing is done in the
  // shared ButtonDebouncer so the edge semantics are host-testable.
  std::array<bool, 3> poll(std::uint32_t nowMs);

 private:
  std::array<int, 3> pins_{{-1, -1, -1}};
  std::array<ButtonDebouncer, 3> debouncers_{};
};

}  // namespace app
