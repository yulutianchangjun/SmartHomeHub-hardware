#include "app/ReconnectScheduler.hpp"

namespace app {
namespace {

std::uint32_t clampBackoff(std::uint32_t base, std::uint32_t initialMs,
                           std::uint32_t maxMs) {
  if (base < initialMs) {
    base = initialMs;
  }
  if (base > maxMs) {
    base = maxMs;
  }
  return base;
}

}  // namespace

ReconnectScheduler::ReconnectScheduler(std::uint32_t initialMs,
                                       std::uint32_t maxMs)
    : initialMs_(initialMs == 0 ? 1 : initialMs),
      maxMs_(maxMs < initialMs_ ? initialMs_ : maxMs),
      backoffMs_(initialMs_) {}

void ReconnectScheduler::reset(std::uint32_t nowMs) {
  backoffMs_ = initialMs_;
  nextAttemptMs_ = nowMs;
}

void ReconnectScheduler::onLinkUp(std::uint32_t nowMs) {
  nextAttemptMs_ = nowMs;
}

void ReconnectScheduler::onLinkLost() { backoffMs_ = initialMs_; }

void ReconnectScheduler::onSessionEstablished() {
  backoffMs_ = initialMs_;
}

bool ReconnectScheduler::due(std::uint32_t nowMs) const {
  return static_cast<std::int32_t>(nowMs - nextAttemptMs_) >= 0;
}

ReconnectPlan ReconnectScheduler::scheduleAfterFailure(
    std::uint32_t nowMs, std::uint32_t randomValue) {
  std::uint32_t base = clampBackoff(backoffMs_, initialMs_, maxMs_);
  const std::uint32_t jitterSpan = base / 4;
  const std::uint32_t jitter =
      jitterSpan > 0 ? randomValue % (jitterSpan + 1) : 0;
  const std::uint32_t delayMs = base - jitter;

  nextAttemptMs_ = nowMs + delayMs;
  backoffMs_ = base > (maxMs_ / 2) ? maxMs_ : base * 2;
  if (backoffMs_ > maxMs_) {
    backoffMs_ = maxMs_;
  }

  ReconnectPlan plan;
  plan.delayMs = delayMs;
  plan.nextBackoffMs = backoffMs_;
  plan.nextAttemptMs = nextAttemptMs_;
  plan.jitterMs = jitter;
  return plan;
}

}  // namespace app
