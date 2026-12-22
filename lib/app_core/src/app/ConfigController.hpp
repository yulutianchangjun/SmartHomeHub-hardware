#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace app {

inline constexpr std::uint32_t kDefaultTelemetryIntervalMs = 5000;
inline constexpr std::uint32_t kDefaultHeartbeatIntervalMs = 30000;
inline constexpr std::uint32_t kMinTelemetryIntervalMs = 2000;
inline constexpr std::uint32_t kMaxTelemetryIntervalMs = 3600000;
inline constexpr std::uint32_t kMinHeartbeatIntervalMs = 5000;
inline constexpr std::uint32_t kMaxHeartbeatIntervalMs = 600000;
inline constexpr const char* kConfigApplyFailedCode = "CONFIG_APPLY_FAILED";

// The subset of configuration this firmware applies at runtime. Only these
// values are persisted in NVS. appliedVersion == 0 means "no persisted config
// yet"; the first valid backend config has version >= 1.
struct RuntimeConfig {
  std::uint32_t appliedVersion = 0;
  std::uint32_t telemetryIntervalMs = kDefaultTelemetryIntervalMs;
  std::uint32_t heartbeatIntervalMs = kDefaultHeartbeatIntervalMs;
};

bool isRuntimeConfigValid(const RuntimeConfig& config);

struct ConfigDecision {
  // True when the inbound envelope had a valid messageId and therefore can be
  // correlated with a config_applied event. Invalid/unparseable messages are
  // dropped without an acknowledgement.
  bool acknowledge = false;
  bool success = false;
  bool changed = false;
  // Value placed in config_applied.data.configVersion. For success this is
  // the applied version after the decision (equal to current.appliedVersion);
  // for a rejected newer config it is the incoming candidate version.
  std::uint32_t reportedVersion = 0;
  RuntimeConfig current{};
  std::string errorCode;
  std::string errorMessage;
};

// Pure, host-testable version/gating/persistence state machine. The injected
// persist callback models writing NVS; the controller only advances in-memory
// applied state after the callback reports success.
class ConfigController {
 public:
  using PersistFn = std::function<bool(const RuntimeConfig&)>;

  ConfigController(RuntimeConfig restored, PersistFn persist);

  ConfigDecision accept(const std::string& payload);

  const RuntimeConfig& current() const { return current_; }

 private:
  RuntimeConfig current_;
  PersistFn persist_;
};

}  // namespace app
