#pragma once

#include <array>
#include <cstdint>

#include "app/Telemetry.hpp"

namespace app {

// Fixed-cadence, wrap-safe telemetry scheduler. It deliberately has no catch-up
// concept: a late start anchors the next interval at the actual start time.
class TelemetryScheduler {
 public:
  TelemetryScheduler(std::uint32_t intervalMs, std::uint32_t startMs);

  void reset(std::uint32_t nowMs);
  void setIntervalMs(std::uint32_t intervalMs);
  std::uint32_t intervalMs() const { return intervalMs_; }
  std::uint32_t lastStartedMs() const { return lastStartedMs_; }
  bool due(std::uint32_t nowMs) const;
  void markStarted(std::uint32_t nowMs);

 private:
  std::uint32_t intervalMs_;
  std::uint32_t lastStartedMs_;
};

// Per-metric sensor_fault rate limiter (>= 30 s between accepted faults).
// isAllowed() is read-only; callers mark() only after a successful publish so
// a failed publish does not consume the metric's window.
class SensorFaultLimiter {
 public:
  static constexpr std::uint32_t kMinIntervalMs = 30000;

  SensorFaultLimiter();

  void reset();
  bool isAllowed(Metric metric, std::uint32_t nowMs) const;
  void mark(Metric metric, std::uint32_t nowMs);

 private:
  struct Entry {
    bool emitted = false;
    std::uint32_t atMs = 0;
  };
  std::array<Entry, kMetricCount> entries_{};
};

}  // namespace app
