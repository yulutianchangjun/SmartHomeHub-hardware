#pragma once

#include <cstdint>

namespace app {

struct ReconnectPlan {
  std::uint32_t delayMs = 0;
  std::uint32_t nextBackoffMs = 0;
  std::uint32_t nextAttemptMs = 0;
  std::uint32_t jitterMs = 0;
};

// Pure reconnect timing state machine extracted from App's MQTT loop. A failed
// attempt delays 0.75..1.0 x the current base (deterministic jitter drawn from
// the injected random value), then doubles the base up to maxMs. Link loss
// resets the base; link-up schedules an immediate attempt. All comparisons are
// wrap-safe for a 32-bit millisecond clock.
class ReconnectScheduler {
 public:
  ReconnectScheduler(std::uint32_t initialMs, std::uint32_t maxMs);

  void reset(std::uint32_t nowMs);
  void onLinkUp(std::uint32_t nowMs);
  void onLinkLost();
  void onSessionEstablished();
  bool due(std::uint32_t nowMs) const;
  ReconnectPlan scheduleAfterFailure(std::uint32_t nowMs,
                                     std::uint32_t randomValue);

  std::uint32_t backoffMs() const { return backoffMs_; }
  std::uint32_t nextAttemptMs() const { return nextAttemptMs_; }

 private:
  std::uint32_t initialMs_;
  std::uint32_t maxMs_;
  std::uint32_t backoffMs_;
  std::uint32_t nextAttemptMs_ = 0;
};

}  // namespace app
