#include "app/TelemetryRuntime.hpp"

namespace app {

TelemetryScheduler::TelemetryScheduler(std::uint32_t intervalMs,
                                       std::uint32_t startMs)
    : intervalMs_(intervalMs), lastStartedMs_(startMs) {}

void TelemetryScheduler::reset(std::uint32_t nowMs) {
  lastStartedMs_ = nowMs;
}

void TelemetryScheduler::setIntervalMs(std::uint32_t intervalMs) {
  intervalMs_ = intervalMs;
}

bool TelemetryScheduler::due(std::uint32_t nowMs) const {
  return static_cast<std::uint32_t>(nowMs - lastStartedMs_) >= intervalMs_;
}

void TelemetryScheduler::markStarted(std::uint32_t nowMs) {
  lastStartedMs_ = nowMs;
}

SensorFaultLimiter::SensorFaultLimiter() { reset(); }

void SensorFaultLimiter::reset() {
  for (Entry& entry : entries_) {
    entry = Entry{};
  }
}

bool SensorFaultLimiter::isAllowed(Metric metric, std::uint32_t nowMs) const {
  const Entry& entry = entries_[static_cast<std::size_t>(metric)];
  if (!entry.emitted) {
    return true;
  }
  return static_cast<std::uint32_t>(nowMs - entry.atMs) >= kMinIntervalMs;
}

void SensorFaultLimiter::mark(Metric metric, std::uint32_t nowMs) {
  Entry& entry = entries_[static_cast<std::size_t>(metric)];
  entry.emitted = true;
  entry.atMs = nowMs;
}

}  // namespace app
