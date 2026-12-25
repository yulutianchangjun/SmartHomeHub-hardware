#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "app/Protocol.hpp"
#include "app/Telemetry.hpp"

namespace app {

// On-board controls mapped from the bill of materials:
//   B1 = GPIO32 (confirm), B2 = GPIO33 (select/next value), B3 = GPIO12 (menu).
// These types are Arduino-free so the complete UX can be exercised on host.
enum class PanelButton : std::uint8_t { B1 = 0, B2 = 1, B3 = 2 };

enum class PanelPage : std::uint8_t {
  Dashboard,
  ResetConfirm,
  PowerMenu,
  ColorMenu,
  BrightnessMenu,
};

struct LocalColorOption {
  const char* name;
  std::uint8_t red;
  std::uint8_t green;
  std::uint8_t blue;
};

inline constexpr std::array<LocalColorOption, 8> kLocalColorOptions{{
    {"RED", 255, 0, 0},
    {"ORANGE", 255, 96, 0},
    {"YELLOW", 255, 220, 0},
    {"GREEN", 0, 255, 0},
    {"CYAN", 0, 255, 255},
    {"BLUE", 0, 0, 255},
    {"PURPLE", 128, 0, 255},
    {"WHITE", 255, 255, 255},
}};

inline constexpr std::array<std::uint8_t, 5> kLocalBrightnessOptions{
    {10, 25, 50, 75, 100}};

inline constexpr std::uint32_t kLocalPanelTimeoutMs = 15000;
inline constexpr std::uint32_t kLocalButtonDebounceMs = 40;
inline constexpr std::size_t kLocalPageLineCount = 8;

// A button event is accepted after it has stayed at the new level for the
// debounce interval. Only a released-to-pressed transition is reported.
class ButtonDebouncer {
 public:
  ButtonDebouncer(std::uint32_t debounceMs = kLocalButtonDebounceMs);
  bool update(bool rawPressed, std::uint32_t nowMs);

 private:
  std::uint32_t debounceMs_;
  bool initialized_ = false;
  bool stable_ = false;
  bool candidate_ = false;
  std::uint32_t candidateSinceMs_ = 0;
};

struct PanelAction {
  bool stateChanged = false;
  bool clearProvisioning = false;
  bool pageChanged = false;
};

// Local UI state machine. It edits DeviceState directly and never builds
// protocol payloads; App is responsible for publishing a state snapshot when
// `stateChanged` is true.
class LocalPanel {
 public:
  LocalPanel();

  PanelAction onButton(PanelButton button, std::uint32_t nowMs,
                       DeviceState& state);
  // Returns true when the inactivity timeout returned to the dashboard.
  bool tick(std::uint32_t nowMs);
  void reset();

  PanelPage page() const { return page_; }
  std::size_t colorIndex() const { return colorIndex_; }
  std::size_t brightnessIndex() const { return brightnessIndex_; }

 private:
  void enterPage(PanelPage page, std::uint32_t nowMs, const DeviceState& state);
  void syncColorIndex(const DeviceState& state);
  void syncBrightnessIndex(const DeviceState& state);

  PanelPage page_ = PanelPage::Dashboard;
  std::size_t colorIndex_ = 7;
  std::size_t brightnessIndex_ = 4;
  std::uint32_t lastInteractionMs_ = 0;
};

// Eight lines of 21-column ASCII suitable for the 128x64 SSD1306: sensor data
// on the dashboard, or a focused confirmation/menu page while one is open.
std::array<std::string, kLocalPageLineCount> buildPanelLines(
    const DeviceState& state, const SensorSnapshot& snapshot,
    const LocalPanel& panel);

}  // namespace app
