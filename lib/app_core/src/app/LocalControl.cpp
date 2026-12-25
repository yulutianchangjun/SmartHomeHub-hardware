#include "app/LocalControl.hpp"

#include <cstdio>
#include <cstdlib>
#include <limits>

namespace app {
namespace {

std::string formatNumber(const SensorSnapshot& snapshot, Metric metric,
                         const char* format) {
  const MetricReading& reading = snapshot[static_cast<std::size_t>(metric)];
  if (!reading.valid) {
    return "--";
  }
  char text[32] = {};
  std::snprintf(text, sizeof(text), format, reading.number);
  return text;
}

}  // namespace

ButtonDebouncer::ButtonDebouncer(std::uint32_t debounceMs)
    : debounceMs_(debounceMs) {}

bool ButtonDebouncer::update(bool rawPressed, std::uint32_t nowMs) {
  if (!initialized_) {
    initialized_ = true;
    stable_ = rawPressed;
    candidate_ = rawPressed;
    candidateSinceMs_ = nowMs;
    return false;
  }
  if (rawPressed != candidate_) {
    candidate_ = rawPressed;
    candidateSinceMs_ = nowMs;
    return false;
  }
  if (candidate_ == stable_) {
    return false;
  }
  if (static_cast<std::uint32_t>(nowMs - candidateSinceMs_) < debounceMs_) {
    return false;
  }
  stable_ = candidate_;
  return stable_;
}

LocalPanel::LocalPanel() { reset(); }

void LocalPanel::reset() {
  page_ = PanelPage::Dashboard;
  colorIndex_ = 7;
  brightnessIndex_ = 4;
  lastInteractionMs_ = 0;
}

void LocalPanel::syncColorIndex(const DeviceState& state) {
  long bestDistance = std::numeric_limits<long>::max();
  std::size_t bestIndex = 0;
  for (std::size_t i = 0; i < kLocalColorOptions.size(); ++i) {
    const LocalColorOption& option = kLocalColorOptions[i];
    const long dr = static_cast<long>(state.ambientRed) - option.red;
    const long dg = static_cast<long>(state.ambientGreen) - option.green;
    const long db = static_cast<long>(state.ambientBlue) - option.blue;
    const long distance = dr * dr + dg * dg + db * db;
    if (distance < bestDistance) {
      bestDistance = distance;
      bestIndex = i;
    }
  }
  colorIndex_ = bestIndex;
}

void LocalPanel::syncBrightnessIndex(const DeviceState& state) {
  long bestDistance = std::numeric_limits<long>::max();
  std::size_t bestIndex = 0;
  for (std::size_t i = 0; i < kLocalBrightnessOptions.size(); ++i) {
    const long distance = std::labs(
        static_cast<long>(state.ambientBrightness) -
        static_cast<long>(kLocalBrightnessOptions[i]));
    if (distance < bestDistance) {
      bestDistance = distance;
      bestIndex = i;
    }
  }
  brightnessIndex_ = bestIndex;
}

void LocalPanel::enterPage(PanelPage page, std::uint32_t nowMs,
                           const DeviceState& state) {
  page_ = page;
  lastInteractionMs_ = nowMs;
  if (page == PanelPage::ColorMenu) {
    syncColorIndex(state);
  } else if (page == PanelPage::BrightnessMenu) {
    syncBrightnessIndex(state);
  }
}

PanelAction LocalPanel::onButton(PanelButton button, std::uint32_t nowMs,
                                 DeviceState& state) {
  PanelAction action;

  if (page_ == PanelPage::Dashboard) {
    if (button == PanelButton::B3) {
      enterPage(PanelPage::ResetConfirm, nowMs, state);
      action.pageChanged = true;
    }
    return action;
  }

  lastInteractionMs_ = nowMs;

  switch (page_) {
    case PanelPage::ResetConfirm:
      if (button == PanelButton::B1) {
        page_ = PanelPage::Dashboard;
        action.clearProvisioning = true;
        action.pageChanged = true;
      } else if (button == PanelButton::B2) {
        page_ = PanelPage::Dashboard;
        action.pageChanged = true;
      } else {
        enterPage(PanelPage::PowerMenu, nowMs, state);
        action.pageChanged = true;
      }
      break;

    case PanelPage::PowerMenu:
      if (button == PanelButton::B1 || button == PanelButton::B2) {
        const bool next = button == PanelButton::B2;
        if (state.ambientPower != next) {
          state.ambientPower = next;
          action.stateChanged = true;
        }
        page_ = PanelPage::Dashboard;
        action.pageChanged = true;
      } else {
        enterPage(PanelPage::ColorMenu, nowMs, state);
        action.pageChanged = true;
      }
      break;

    case PanelPage::ColorMenu:
      if (button == PanelButton::B2) {
        colorIndex_ = (colorIndex_ + 1) % kLocalColorOptions.size();
      } else if (button == PanelButton::B1) {
        const LocalColorOption& option = kLocalColorOptions[colorIndex_];
        if (state.ambientRed != option.red ||
            state.ambientGreen != option.green ||
            state.ambientBlue != option.blue) {
          state.ambientRed = option.red;
          state.ambientGreen = option.green;
          state.ambientBlue = option.blue;
          action.stateChanged = true;
        }
        page_ = PanelPage::Dashboard;
        action.pageChanged = true;
      } else {
        enterPage(PanelPage::BrightnessMenu, nowMs, state);
        action.pageChanged = true;
      }
      break;

    case PanelPage::BrightnessMenu:
      if (button == PanelButton::B2) {
        brightnessIndex_ =
            (brightnessIndex_ + 1) % kLocalBrightnessOptions.size();
      } else if (button == PanelButton::B1) {
        const int next =
            static_cast<int>(kLocalBrightnessOptions[brightnessIndex_]);
        if (state.ambientBrightness != next) {
          state.ambientBrightness = next;
          action.stateChanged = true;
        }
        page_ = PanelPage::Dashboard;
        action.pageChanged = true;
      } else {
        page_ = PanelPage::Dashboard;
        action.pageChanged = true;
      }
      break;

    case PanelPage::Dashboard:
      break;
  }
  return action;
}

bool LocalPanel::tick(std::uint32_t nowMs) {
  if (page_ == PanelPage::Dashboard) {
    return false;
  }
  if (static_cast<std::uint32_t>(nowMs - lastInteractionMs_) <
      kLocalPanelTimeoutMs) {
    return false;
  }
  page_ = PanelPage::Dashboard;
  return true;
}

std::array<std::string, kLocalPageLineCount> buildPanelLines(
    const DeviceState& state, const SensorSnapshot& snapshot,
    const LocalPanel& panel) {
  std::array<std::string, kLocalPageLineCount> lines{};
  char text[64] = {};

  switch (panel.page()) {
    case PanelPage::Dashboard: {
      lines[0] = "SmartHomeHub";
      const std::string temperature =
          formatNumber(snapshot, Metric::Temperature, "%.1fC");
      const std::string humidity =
          formatNumber(snapshot, Metric::Humidity, "%.1f%%");
      lines[1] = "T:" + temperature + " H:" + humidity;
      const std::string pressure =
          formatNumber(snapshot, Metric::Pressure, "%.0fhPa");
      const std::string illuminance =
          formatNumber(snapshot, Metric::Illuminance, "%.0flx");
      lines[2] = "P:" + pressure + " L:" + illuminance;

      const MetricReading& presence =
          snapshot[static_cast<std::size_t>(Metric::Presence)];
      lines[3] = "Presence: ";
      lines[3] += presence.valid ? (presence.presence ? "YES" : "NO") : "--";

      std::snprintf(text, sizeof(text), "FAN:%s AMB:%s %d%%",
                    state.fanPower ? "ON" : "OFF",
                    state.ambientPower ? "ON" : "OFF",
                    state.ambientBrightness);
      lines[4] = text;
      std::snprintf(text, sizeof(text), "RGB:%d,%d,%d", state.ambientRed,
                    state.ambientGreen, state.ambientBlue);
      lines[5] = text;
      lines[6] = "B3: MENU";
      break;
    }

    case PanelPage::ResetConfirm: {
      lines[0] = "RESET WIFI CONFIG?";
      lines[1] = "Clears saved network";
      lines[2] = "and device identity.";
      lines[3] = "B1: CONFIRM";
      lines[4] = "B2: CANCEL";
      lines[5] = "B3: NEXT";
      lines[6] = "15s timeout: exit";
      break;
    }

    case PanelPage::PowerMenu: {
      lines[0] = "AMBIENT LIGHT";
      lines[1] = "POWER";
      lines[2] = state.ambientPower ? "Now: ON" : "Now: OFF";
      lines[3] = "B2: TURN ON";
      lines[4] = "B1: TURN OFF";
      lines[5] = "B3: NEXT MENU";
      lines[6] = "15s timeout: exit";
      break;
    }

    case PanelPage::ColorMenu: {
      const LocalColorOption& option =
          kLocalColorOptions[panel.colorIndex()];
      lines[0] = "COLOR SELECT";
      std::snprintf(text, sizeof(text), "%s %u/%u", option.name,
                    static_cast<unsigned>(panel.colorIndex() + 1),
                    static_cast<unsigned>(kLocalColorOptions.size()));
      lines[1] = text;
      std::snprintf(text, sizeof(text), "R:%u G:%u B:%u",
                    static_cast<unsigned>(option.red),
                    static_cast<unsigned>(option.green),
                    static_cast<unsigned>(option.blue));
      lines[2] = text;
      lines[3] = "B2: NEXT COLOR";
      lines[4] = "B1: CONFIRM";
      lines[5] = "B3: NEXT MENU";
      lines[6] = "15s timeout: exit";
      break;
    }

    case PanelPage::BrightnessMenu: {
      const int level = kLocalBrightnessOptions[panel.brightnessIndex()];
      lines[0] = "BRIGHTNESS";
      std::snprintf(text, sizeof(text), "LEVEL: %d%%", level);
      lines[1] = text;
      const int blocks = level / 10;
      lines[2] = "[";
      lines[2].append(static_cast<std::size_t>(blocks), '#');
      lines[2].append(static_cast<std::size_t>(10 - blocks), '-');
      lines[2] += "]";
      lines[3] = "B2: NEXT LEVEL";
      lines[4] = "B1: CONFIRM";
      lines[5] = "B3: NEXT MENU";
      lines[6] = "15s timeout: exit";
      break;
    }
  }

  return lines;
}

}  // namespace app
