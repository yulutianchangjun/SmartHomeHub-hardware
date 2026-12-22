#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "app/Protocol.hpp"
#include "app/Telemetry.hpp"

namespace app {

// DEVICE-engine rule snapshot handling, device-local rule evaluation and
// automation_applied / automation_executed event builders.
// This module is Arduino-independent so it can be exercised by host tests.

enum class AutomationOperator { Gt, Gte, Lt, Lte, Eq, Ne };
enum class AutomationActionKind {
  FanSetPower,
  AmbientLightSetPower,
  AmbientLightSetBrightness,
  AmbientLightSetColor,
  BuzzerSetPower,
  DisplaySetPower,
};
enum class AutomationEdge { Activated, Deactivated };
enum class AutomationMode { Automatic, Manual };

struct AutomationAction {
  AutomationActionKind kind = AutomationActionKind::FanSetPower;
  bool boolValue = false;
  int brightness = 0;
  int red = 0;
  int green = 0;
  int blue = 0;
};

struct AutomationRule {
  std::string ruleId;
  std::string name;
  std::int64_t version = 0;
  std::int64_t priority = 0;
  Metric metric = Metric::Temperature;
  AutomationOperator op = AutomationOperator::Gt;
  double value = 0.0;
  bool boolValue = false;
  double hysteresis = 0.0;
  std::uint32_t cooldownMs = 0;
  std::vector<AutomationAction> onTrue;
  std::vector<AutomationAction> onFalse;
};

struct AutomationSnapshot {
  std::int64_t automationVersion = 0;
  std::vector<AutomationRule> rules;
};

// Only fan.setPower has a real actuator on this firmware build. The other
// white-listed actions are parsed for protocol validation and can be enabled
// here once matching local drivers exist.
struct AutomationCapabilities {
  bool fanSetPower = false;
  bool ambientLightSetPower = false;
  bool ambientLightSetBrightness = false;
  bool ambientLightSetColor = false;
  bool buzzerSetPower = false;
  bool displaySetPower = false;
};

inline constexpr AutomationCapabilities kFanOnlyAutomationCapabilities{
    /*fanSetPower=*/true,
    /*ambientLightSetPower=*/false,
    /*ambientLightSetBrightness=*/false,
    /*ambientLightSetColor=*/false,
    /*buzzerSetPower=*/false,
    /*displaySetPower=*/false};

inline constexpr AutomationCapabilities kAllAutomationCapabilities{
    true, true, true, true, true, true};

struct AutomationCandidate {
  bool reliable = false;
  std::string messageId;
  std::int64_t automationVersion = 0;
};

// Best-effort extraction of fields needed to correlate a failure receipt. A
// reliable candidate always gets an automation_applied reply, even when the
// remainder of the envelope or snapshot is invalid.
AutomationCandidate inspectAutomationCandidate(const std::string& payload);

bool parseAutomationEnvelope(const std::string& payload,
                             std::string& messageId,
                             std::int64_t& automationVersion,
                             std::string& error);
// Complete schema validation: envelope, <=16 rules, field types, hysteresis
// constraints, action parameter shapes, duplicate rule ids and device
// capabilities. Rules are sorted by priority ASC then ruleId ASC.
bool parseAutomationPayload(const std::string& payload,
                            const AutomationCapabilities& capabilities,
                            AutomationSnapshot& snapshot, std::string& error);

std::string buildAutomationAppliedJson(const std::string& messageId,
                                       const std::string& correlationId,
                                       int64_t timestampMs,
                                       int64_t automationVersion, bool success,
                                       const std::string& errorMessage = "");
std::string buildAutomationExecutedJson(const std::string& messageId,
                                        int64_t timestampMs,
                                        const std::string& ruleId,
                                        int64_t ruleVersion,
                                        AutomationEdge edge, bool success,
                                        const std::string& errorCode = "",
                                        const std::string& errorMessage = "");

struct AutomationActionResult {
  bool success = false;
  std::string errorCode;
  std::string errorMessage;
};

using AutomationActionExecutor =
    std::function<AutomationActionResult(const AutomationAction&)>;

// Reuses the same DeviceState and fan output path as the command handler, but
// writes no command/ack/result messages and publishes no MQTT itself.
class DeviceActionExecutor {
 public:
  using FanWriter = std::function<bool(bool)>;
  DeviceActionExecutor(DeviceState& state, FanWriter fanWriter);
  AutomationActionResult execute(const AutomationAction& action) const;

 private:
  DeviceState& state_;
  FanWriter fanWriter_;
};

struct AutomationOutcome {
  std::string ruleId;
  std::int64_t ruleVersion = 0;
  AutomationEdge edge = AutomationEdge::Activated;
  bool success = false;
  std::string errorCode;
  std::string errorMessage;
};

struct AutomationDecision {
  bool acknowledge = false;
  bool success = false;
  bool changed = false;
  std::int64_t reportedVersion = 0;
  std::string messageId;
  std::string errorCode;
  std::string errorMessage;
  std::vector<AutomationOutcome> outcomes;
};

class AutomationController {
 public:
  using PersistFn =
      std::function<bool(const AutomationSnapshot&, const std::string&)>;

  AutomationController(AutomationSnapshot initial,
                       AutomationCapabilities capabilities,
                       PersistFn persist = {});

  // Applies only a strictly higher, fully valid snapshot after persistence
  // succeeds. Equal/lower versions are idempotent receipts without reset,
  // replay or writes. A higher applied snapshot resets all runtime state and,
  // in automatic mode, immediately evaluates the latest valid cached sample.
  AutomationDecision accept(const std::string& payload, uint32_t nowMs,
                            const AutomationActionExecutor& executor);

  // Updates the latest-valid cache for valid readings and, in automatic mode,
  // evaluates only rules whose metric is valid in this fresh sample.
  std::vector<AutomationOutcome> onSample(
      const SensorSnapshot& snapshot, uint32_t nowMs,
      const AutomationActionExecutor& executor);

  // Same mode is a no-op. Manual -> Automatic resets all runtime state and
  // evaluates the latest valid cache immediately; Manual does not evaluate.
  std::vector<AutomationOutcome> setMode(AutomationMode mode, uint32_t nowMs,
                                        const AutomationActionExecutor& executor);

  AutomationMode mode() const { return mode_; }
  const AutomationSnapshot& snapshot() const { return snapshot_; }

 private:
  struct RuleRuntime {
    bool active = false;
    bool hasLastTriggered = false;
    uint32_t lastTriggeredAtMs = 0;
  };

  void resetRuntime();
  void evaluateMetric(std::size_t metricIndex, uint32_t nowMs,
                      const AutomationActionExecutor& executor,
                      std::vector<AutomationOutcome>& outcomes);
  void evaluateCache(uint32_t nowMs,
                     const AutomationActionExecutor& executor,
                     std::vector<AutomationOutcome>& outcomes);

  AutomationSnapshot snapshot_;
  AutomationCapabilities capabilities_;
  PersistFn persist_;
  AutomationMode mode_ = AutomationMode::Automatic;
  std::vector<RuleRuntime> runtime_;
  SensorSnapshot latestValid_{};
};

}  // namespace app
