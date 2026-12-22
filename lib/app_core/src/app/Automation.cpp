#include "app/Automation.hpp"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace app {
namespace {

constexpr const char* kAutomationApplyFailedCode = "AUTOMATION_APPLY_FAILED";
constexpr const char* kCommandExecutionFailedCode = "COMMAND_EXECUTION_FAILED";

bool hasOnlyKeys(JsonObject object,
                 std::initializer_list<const char*> allowed) {
  for (JsonPair pair : object) {
    const char* key = pair.key().c_str();
    bool found = false;
    for (const char* candidate : allowed) {
      if (std::strcmp(key, candidate) == 0) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

bool hasKey(JsonObject object, const char* key) {
  for (JsonPair pair : object) {
    if (std::strcmp(pair.key().c_str(), key) == 0) {
      return true;
    }
  }
  return false;
}

bool readString(JsonVariant value, std::string& out) {
  if (!value.is<const char*>()) {
    return false;
  }
  const char* text = value.as<const char*>();
  if (text == nullptr) {
    return false;
  }
  out.assign(text);
  return true;
}

// Only JSON integer variants (not floats or booleans).
bool readInt64(JsonVariant value, std::int64_t& out) {
  if (!value.is<std::int64_t>() || value.is<bool>()) {
    return false;
  }
  out = value.as<std::int64_t>();
  return true;
}

bool isNumberVariant(JsonVariant value) {
  if (value.is<bool>()) {
    return false;
  }
  return value.is<double>() || value.is<std::int64_t>() ||
         value.is<std::uint64_t>();
}

bool readDouble(JsonVariant value, double& out) {
  if (!isNumberVariant(value)) {
    return false;
  }
  out = value.as<double>();
  return std::isfinite(out);
}

bool isLowerHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool isRuleUuid(const std::string& value) {
  if (value.size() != 36) {
    return false;
  }
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (value[i] != '-') {
        return false;
      }
    } else if (!isLowerHex(value[i])) {
      return false;
    }
  }
  const char version = value[14];
  const char variant = value[19];
  if (version < '1' || version > '5') {
    return false;
  }
  return variant == '8' || variant == '9' || variant == 'a' || variant == 'b';
}

std::size_t utf8CodePointCount(const std::string& value) {
  std::size_t count = 0;
  for (unsigned char c : value) {
    if ((c & 0xC0U) != 0x80U) {
      ++count;
    }
  }
  return count;
}

bool hasVisibleName(const std::string& value) {
  for (unsigned char c : value) {
    if (!std::isspace(c)) {
      return true;
    }
  }
  return false;
}

bool readMetricName(const std::string& name, Metric& metric) {
  if (name == "temperature") {
    metric = Metric::Temperature;
  } else if (name == "humidity") {
    metric = Metric::Humidity;
  } else if (name == "pressure") {
    metric = Metric::Pressure;
  } else if (name == "illuminance") {
    metric = Metric::Illuminance;
  } else if (name == "presence") {
    metric = Metric::Presence;
  } else {
    return false;
  }
  return true;
}

bool parseOperator(const std::string& name, AutomationOperator& op) {
  if (name == "gt") {
    op = AutomationOperator::Gt;
  } else if (name == "gte") {
    op = AutomationOperator::Gte;
  } else if (name == "lt") {
    op = AutomationOperator::Lt;
  } else if (name == "lte") {
    op = AutomationOperator::Lte;
  } else if (name == "eq") {
    op = AutomationOperator::Eq;
  } else if (name == "ne") {
    op = AutomationOperator::Ne;
  } else {
    return false;
  }
  return true;
}

bool isNumericMetric(Metric metric) { return metric != Metric::Presence; }

bool actionAllowedByCapabilities(AutomationActionKind kind,
                                 const AutomationCapabilities& capabilities) {
  switch (kind) {
    case AutomationActionKind::FanSetPower:
      return capabilities.fanSetPower;
    case AutomationActionKind::AmbientLightSetPower:
      return capabilities.ambientLightSetPower;
    case AutomationActionKind::AmbientLightSetBrightness:
      return capabilities.ambientLightSetBrightness;
    case AutomationActionKind::AmbientLightSetColor:
      return capabilities.ambientLightSetColor;
    case AutomationActionKind::BuzzerSetPower:
      return capabilities.buzzerSetPower;
    case AutomationActionKind::DisplaySetPower:
      return capabilities.displaySetPower;
  }
  return false;
}

bool parseBoolParam(JsonObject params, bool& value) {
  JsonVariant variant = params["value"];
  if (!variant.is<bool>()) {
    return false;
  }
  value = variant.as<bool>();
  return true;
}

bool parseIntParam(JsonObject params, const char* key, std::int64_t& value) {
  return readInt64(params[key], value);
}

bool parseAction(JsonVariant variant, AutomationAction& out,
                 std::string& error) {
  if (!variant.is<JsonObject>()) {
    error = "Action must be an object";
    return false;
  }
  JsonObject object = variant.as<JsonObject>();
  if (!hasOnlyKeys(object, {"component", "action", "params"})) {
    error = "Action has an unknown field";
    return false;
  }
  std::string component;
  std::string action;
  if (!readString(object["component"], component) ||
      !readString(object["action"], action)) {
    error = "Action component/action must be strings";
    return false;
  }
  JsonVariant paramsVariant = object["params"];
  if (!paramsVariant.is<JsonObject>()) {
    error = "Action params must be an object";
    return false;
  }
  JsonObject params = paramsVariant.as<JsonObject>();

  AutomationAction parsed;
  if (component == "fan" && action == "setPower") {
    parsed.kind = AutomationActionKind::FanSetPower;
    if (!hasOnlyKeys(params, {"value"}) ||
        !parseBoolParam(params, parsed.boolValue)) {
      error = "fan.setPower requires only boolean params.value";
      return false;
    }
  } else if (component == "ambient_light" && action == "setPower") {
    parsed.kind = AutomationActionKind::AmbientLightSetPower;
    if (!hasOnlyKeys(params, {"value"}) ||
        !parseBoolParam(params, parsed.boolValue)) {
      error = "ambient_light.setPower requires only boolean params.value";
      return false;
    }
  } else if (component == "ambient_light" && action == "setBrightness") {
    parsed.kind = AutomationActionKind::AmbientLightSetBrightness;
    std::int64_t value = 0;
    if (!hasOnlyKeys(params, {"value"}) ||
        !parseIntParam(params, "value", value) || value < 0 || value > 100) {
      error = "ambient_light.setBrightness requires integer params.value 0..100";
      return false;
    }
    parsed.brightness = static_cast<int>(value);
  } else if (component == "ambient_light" && action == "setColor") {
    parsed.kind = AutomationActionKind::AmbientLightSetColor;
    std::int64_t red = 0;
    std::int64_t green = 0;
    std::int64_t blue = 0;
    JsonVariant colorVariant = params["value"];
    if (!hasOnlyKeys(params, {"value"}) || !colorVariant.is<JsonObject>()) {
      error = "ambient_light.setColor requires only object params.value";
      return false;
    }
    JsonObject color = colorVariant.as<JsonObject>();
    if (!hasOnlyKeys(color, {"r", "g", "b"}) ||
        !parseIntParam(color, "r", red) ||
        !parseIntParam(color, "g", green) ||
        !parseIntParam(color, "b", blue) || red < 0 || red > 255 ||
        green < 0 || green > 255 || blue < 0 || blue > 255) {
      error = "ambient_light.setColor requires integer value.r/g/b in 0..255";
      return false;
    }
    parsed.red = static_cast<int>(red);
    parsed.green = static_cast<int>(green);
    parsed.blue = static_cast<int>(blue);
  } else if (component == "buzzer" && action == "setPower") {
    parsed.kind = AutomationActionKind::BuzzerSetPower;
    if (!hasOnlyKeys(params, {"value"}) ||
        !parseBoolParam(params, parsed.boolValue)) {
      error = "buzzer.setPower requires only boolean params.value";
      return false;
    }
  } else if (component == "display" && action == "setPower") {
    parsed.kind = AutomationActionKind::DisplaySetPower;
    if (!hasOnlyKeys(params, {"value"}) ||
        !parseBoolParam(params, parsed.boolValue)) {
      error = "display.setPower requires only boolean params.value";
      return false;
    }
  } else {
    error = "Action is not in the six-action whitelist";
    return false;
  }
  out = parsed;
  return true;
}

bool parseActionArray(JsonVariant variant, std::vector<AutomationAction>& out,
                      std::string& error) {
  if (!variant.is<JsonArray>()) {
    error = "Action list must be an array";
    return false;
  }
  JsonArray array = variant.as<JsonArray>();
  if (array.size() < 1 || array.size() > 8) {
    error = "Action list must contain 1..8 items";
    return false;
  }
  out.clear();
  out.reserve(array.size());
  for (JsonVariant item : array) {
    AutomationAction action;
    if (!parseAction(item, action, error)) {
      return false;
    }
    out.push_back(action);
  }
  return true;
}

bool parseRule(JsonVariant variant, AutomationRule& out, std::string& error) {
  if (!variant.is<JsonObject>()) {
    error = "Rule must be an object";
    return false;
  }
  JsonObject object = variant.as<JsonObject>();
  if (!hasOnlyKeys(object, {"ruleId", "name", "version", "priority", "trigger",
                            "condition", "onTrue", "onFalse", "cooldownMs"})) {
    error = "Rule has an unknown field";
    return false;
  }

  AutomationRule rule;
  if (!readString(object["ruleId"], rule.ruleId) || !isRuleUuid(rule.ruleId)) {
    error = "ruleId must be a lowercase UUID";
    return false;
  }
  if (!readString(object["name"], rule.name) || rule.name.empty() ||
      utf8CodePointCount(rule.name) > 80 || !hasVisibleName(rule.name)) {
    error = "name must be 1..80 non-blank characters";
    return false;
  }
  if (!readInt64(object["version"], rule.version) || rule.version < 1) {
    error = "version must be an integer >= 1";
    return false;
  }
  if (!readInt64(object["priority"], rule.priority) || rule.priority < 0 ||
      rule.priority > 1000) {
    error = "priority must be an integer 0..1000";
    return false;
  }

  JsonVariant triggerVariant = object["trigger"];
  if (!triggerVariant.is<JsonObject>()) {
    error = "trigger must be an object";
    return false;
  }
  JsonObject trigger = triggerVariant.as<JsonObject>();
  if (!hasOnlyKeys(trigger, {"metric"})) {
    error = "trigger has an unknown field";
    return false;
  }
  std::string metricName;
  if (!readString(trigger["metric"], metricName) ||
      !readMetricName(metricName, rule.metric)) {
    error = "trigger.metric is not an allowed metric";
    return false;
  }

  JsonVariant conditionVariant = object["condition"];
  if (!conditionVariant.is<JsonObject>()) {
    error = "condition must be an object";
    return false;
  }
  JsonObject condition = conditionVariant.as<JsonObject>();
  if (!hasOnlyKeys(condition, {"operator", "value", "hysteresis"})) {
    error = "condition has an unknown field";
    return false;
  }
  std::string operatorName;
  if (!readString(condition["operator"], operatorName) ||
      !parseOperator(operatorName, rule.op)) {
    error = "condition.operator is not allowed";
    return false;
  }

  const bool presence = rule.metric == Metric::Presence;
  if (presence) {
    if (rule.op != AutomationOperator::Eq &&
        rule.op != AutomationOperator::Ne) {
      error = "presence only supports eq/ne";
      return false;
    }
    JsonVariant valueVariant = condition["value"];
    if (!valueVariant.is<bool>()) {
      error = "presence condition.value must be boolean";
      return false;
    }
    rule.boolValue = valueVariant.as<bool>();
    if (hasKey(condition, "hysteresis")) {
      error = "presence condition must not define hysteresis";
      return false;
    }
  } else {
    JsonVariant valueVariant = condition["value"];
    if (!readDouble(valueVariant, rule.value)) {
      error = "numeric condition.value must be a finite number";
      return false;
    }
    if (hasKey(condition, "hysteresis")) {
      double hysteresis = 0.0;
      if (!readDouble(condition["hysteresis"], hysteresis) ||
          hysteresis < 0.0 || hysteresis > 100000.0) {
        error = "condition.hysteresis must be 0..100000";
        return false;
      }
      if ((rule.op == AutomationOperator::Eq ||
           rule.op == AutomationOperator::Ne) &&
          hysteresis != 0.0) {
        error = "eq/ne conditions require hysteresis 0 when present";
        return false;
      }
      rule.hysteresis = hysteresis;
    }
  }

  if (!parseActionArray(object["onTrue"], rule.onTrue, error)) {
    return false;
  }
  if (hasKey(object, "onFalse")) {
    if (!parseActionArray(object["onFalse"], rule.onFalse, error)) {
      return false;
    }
  }
  if (hasKey(object, "cooldownMs")) {
    std::int64_t cooldown = 0;
    if (!readInt64(object["cooldownMs"], cooldown) || cooldown < 0 ||
        cooldown > 3600000) {
      error = "cooldownMs must be an integer 0..3600000";
      return false;
    }
    rule.cooldownMs = static_cast<std::uint32_t>(cooldown);
  }
  out = rule;
  return true;
}

bool isValidErrorCode(const std::string& code) {
  if (code.size() < 3 || code.size() > 64 || code[0] < 'A' || code[0] > 'Z') {
    return false;
  }
  for (std::size_t i = 1; i < code.size(); ++i) {
    const char c = code[i];
    if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
      return false;
    }
  }
  return true;
}

std::string clippedMessage(const std::string& message, const char* fallback) {
  if (message.empty()) {
    return std::string(fallback);
  }
  constexpr std::size_t kMaxBytes = 256;
  if (message.size() <= kMaxBytes) {
    return message;
  }
  std::size_t end = kMaxBytes;
  while (end > 0 && end < message.size() &&
         (static_cast<unsigned char>(message[end]) & 0xC0U) == 0x80U) {
    --end;
  }
  return message.substr(0, end);
}

void putEnvelope(JsonObject root, const std::string& messageId,
                 int64_t timestampMs, const char* type) {
  root["schemaVersion"] = kSchemaVersion;
  root["messageId"] = messageId;
  root["timestamp"] = timestampMs;
  root["source"] = "esp32";
  root["type"] = type;
}

std::string serialize(const JsonDocument& doc) {
  std::string output;
  serializeJson(doc, output);
  return output;
}

}  // namespace

AutomationCandidate inspectAutomationCandidate(const std::string& payload) {
  AutomationCandidate candidate;
  if (payload.empty() || payload.size() > kMaxPayloadBytes) {
    return candidate;
  }
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) {
    return candidate;
  }
  JsonObject root = doc.as<JsonObject>();
  std::string messageId;
  if (!readString(root["messageId"], messageId) ||
      !isProtocolId(messageId)) {
    return candidate;
  }
  std::string type;
  if (!readString(root["type"], type) || type != "automation") {
    return candidate;
  }
  JsonVariant dataVariant = root["data"];
  if (!dataVariant.is<JsonObject>()) {
    return candidate;
  }
  std::int64_t version = 0;
  if (!readInt64(dataVariant["automationVersion"], version) || version < 0) {
    return candidate;
  }
  candidate.reliable = true;
  candidate.messageId = messageId;
  candidate.automationVersion = version;
  return candidate;
}

bool parseAutomationEnvelope(const std::string& payload,
                             std::string& messageId,
                             std::int64_t& automationVersion,
                             std::string& error) {
  if (payload.empty() || payload.size() > kMaxPayloadBytes) {
    error = "payload is empty or too large";
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) {
    error = "payload is not a JSON object";
    return false;
  }
  JsonObject root = doc.as<JsonObject>();
  if (!hasOnlyKeys(root, {"schemaVersion", "messageId", "correlationId",
                          "timestamp", "source", "type", "data"})) {
    error = "unknown envelope field";
    return false;
  }
  std::string schemaVersion;
  if (!readString(root["schemaVersion"], schemaVersion) ||
      schemaVersion != kSchemaVersion) {
    error = "invalid schemaVersion";
    return false;
  }
  if (!readString(root["messageId"], messageId) ||
      !isProtocolId(messageId)) {
    error = "invalid messageId";
    return false;
  }
  if (hasKey(root, "correlationId") && !root["correlationId"].isNull()) {
    std::string correlationId;
    if (!readString(root["correlationId"], correlationId) ||
        !isProtocolId(correlationId)) {
      error = "invalid correlationId";
      return false;
    }
  }
  std::int64_t timestamp = 0;
  if (!readInt64(root["timestamp"], timestamp) || timestamp < kMinEpochMs) {
    error = "invalid timestamp";
    return false;
  }
  std::string source;
  if (!readString(root["source"], source) || source != "backend") {
    error = "source must be backend";
    return false;
  }
  std::string type;
  if (!readString(root["type"], type) || type != "automation") {
    error = "type must be automation";
    return false;
  }
  JsonVariant dataVariant = root["data"];
  if (!dataVariant.is<JsonObject>()) {
    error = "data must be an object";
    return false;
  }
  if (!readInt64(dataVariant["automationVersion"], automationVersion) ||
      automationVersion < 0) {
    error = "automationVersion must be an integer >= 0";
    return false;
  }
  return true;
}

bool parseAutomationPayload(const std::string& payload,
                            const AutomationCapabilities& capabilities,
                            AutomationSnapshot& snapshot, std::string& error) {
  std::string messageId;
  std::int64_t version = 0;
  if (!parseAutomationEnvelope(payload, messageId, version, error)) {
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) {
    error = "payload is not a JSON object";
    return false;
  }
  JsonObject data = doc["data"].as<JsonObject>();
  if (!hasOnlyKeys(data, {"automationVersion", "rules"})) {
    error = "data has an unknown field";
    return false;
  }
  JsonVariant rulesVariant = data["rules"];
  if (!rulesVariant.is<JsonArray>()) {
    error = "data.rules must be an array";
    return false;
  }
  JsonArray rulesArray = rulesVariant.as<JsonArray>();
  if (rulesArray.size() > 16) {
    error = "data.rules exceeds the 16-rule limit";
    return false;
  }

  AutomationSnapshot parsed;
  parsed.automationVersion = version;
  parsed.rules.reserve(rulesArray.size());
  std::set<std::string> ruleIds;
  for (JsonVariant item : rulesArray) {
    AutomationRule rule;
    if (!parseRule(item, rule, error)) {
      return false;
    }
    if (!ruleIds.insert(rule.ruleId).second) {
      error = "duplicate ruleId";
      return false;
    }
    for (const AutomationAction& action : rule.onTrue) {
      if (!actionAllowedByCapabilities(action.kind, capabilities)) {
        error = "rule uses an action not enabled for this device capability";
        return false;
      }
    }
    for (const AutomationAction& action : rule.onFalse) {
      if (!actionAllowedByCapabilities(action.kind, capabilities)) {
        error = "rule uses an action not enabled for this device capability";
        return false;
      }
    }
    parsed.rules.push_back(std::move(rule));
  }
  std::sort(parsed.rules.begin(), parsed.rules.end(),
            [](const AutomationRule& left, const AutomationRule& right) {
              if (left.priority != right.priority) {
                return left.priority < right.priority;
              }
              return left.ruleId < right.ruleId;
            });
  snapshot = std::move(parsed);
  return true;
}

std::string buildAutomationAppliedJson(const std::string& messageId,
                                       const std::string& correlationId,
                                       int64_t timestampMs,
                                       int64_t automationVersion, bool success,
                                       const std::string& errorMessage) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  root["correlationId"] = correlationId;
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "automation_applied";
  data["severity"] = success ? "INFO" : "ERROR";
  data["automationVersion"] = automationVersion;
  data["success"] = success;
  if (!success) {
    JsonObject error = data["error"].to<JsonObject>();
    error["code"] = kAutomationApplyFailedCode;
    error["message"] =
        clippedMessage(errorMessage, "Automation snapshot could not be applied");
  }
  return serialize(doc);
}

std::string buildAutomationExecutedJson(
    const std::string& messageId, int64_t timestampMs,
    const std::string& ruleId, int64_t ruleVersion, AutomationEdge edge,
    bool success, const std::string& errorCode,
    const std::string& errorMessage) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "automation_executed";
  data["severity"] = success ? "INFO" : "ERROR";
  data["ruleId"] = ruleId;
  data["ruleVersion"] = ruleVersion;
  data["edge"] =
      edge == AutomationEdge::Activated ? "activated" : "deactivated";
  data["success"] = success;
  if (!success) {
    JsonObject error = data["error"].to<JsonObject>();
    error["code"] = isValidErrorCode(errorCode) ? errorCode
                                                : kCommandExecutionFailedCode;
    error["message"] =
        clippedMessage(errorMessage, "Automation action failed");
  }
  return serialize(doc);
}

DeviceActionExecutor::DeviceActionExecutor(DeviceState& state,
                                           FanWriter fanWriter)
    : state_(state), fanWriter_(std::move(fanWriter)) {}

AutomationActionResult DeviceActionExecutor::execute(
    const AutomationAction& action) const {
  AutomationActionResult result;
  if (action.kind != AutomationActionKind::FanSetPower) {
    result.success = false;
    result.errorCode = "COMMAND_UNSUPPORTED";
    result.errorMessage = "Action is not supported by this device";
    return result;
  }
  if (!fanWriter_ || !fanWriter_(action.boolValue)) {
    result.success = false;
    result.errorCode = kCommandExecutionFailedCode;
    result.errorMessage = "Fan GPIO write failed";
    return result;
  }
  state_.fanPower = action.boolValue;
  result.success = true;
  return result;
}

AutomationController::AutomationController(AutomationSnapshot initial,
                                           AutomationCapabilities capabilities,
                                           PersistFn persist)
    : snapshot_(std::move(initial)),
      capabilities_(capabilities),
      persist_(std::move(persist)) {
  std::sort(snapshot_.rules.begin(), snapshot_.rules.end(),
            [](const AutomationRule& left, const AutomationRule& right) {
              if (left.priority != right.priority) {
                return left.priority < right.priority;
              }
              return left.ruleId < right.ruleId;
            });
  resetRuntime();
}

void AutomationController::resetRuntime() {
  runtime_.assign(snapshot_.rules.size(), RuleRuntime{});
}

AutomationDecision AutomationController::accept(
    const std::string& payload, uint32_t nowMs,
    const AutomationActionExecutor& executor) {
  AutomationDecision decision;
  const AutomationCandidate candidate =
      inspectAutomationCandidate(payload);
  if (!candidate.reliable) {
    return decision;
  }
  decision.acknowledge = true;
  decision.messageId = candidate.messageId;
  decision.reportedVersion = candidate.automationVersion;

  std::string messageId;
  std::int64_t version = 0;
  std::string error;
  if (!parseAutomationEnvelope(payload, messageId, version, error)) {
    decision.errorCode = kAutomationApplyFailedCode;
    decision.errorMessage = "Invalid automation envelope: " + error;
    return decision;
  }
  decision.reportedVersion = version;

  if (version <= snapshot_.automationVersion) {
    decision.success = true;
    decision.changed = false;
    decision.reportedVersion = snapshot_.automationVersion;
    return decision;
  }

  AutomationSnapshot next;
  if (!parseAutomationPayload(payload, capabilities_, next, error)) {
    decision.errorCode = kAutomationApplyFailedCode;
    decision.errorMessage = "Invalid automation snapshot: " + error;
    return decision;
  }
  if (!persist_ || !persist_(next, payload)) {
    decision.errorCode = kAutomationApplyFailedCode;
    decision.errorMessage =
        "Failed to persist automation snapshot to NVS; previous snapshot kept";
    return decision;
  }

  snapshot_ = std::move(next);
  resetRuntime();
  decision.success = true;
  decision.changed = true;
  decision.reportedVersion = snapshot_.automationVersion;
  if (mode_ == AutomationMode::Automatic) {
    evaluateCache(nowMs, executor, decision.outcomes);
  }
  return decision;
}

std::vector<AutomationOutcome> AutomationController::onSample(
    const SensorSnapshot& snapshot, uint32_t nowMs,
    const AutomationActionExecutor& executor) {
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    if (snapshot[i].valid) {
      latestValid_[i] = snapshot[i];
    }
  }
  std::vector<AutomationOutcome> outcomes;
  if (mode_ != AutomationMode::Automatic) {
    return outcomes;
  }
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    if (snapshot[i].valid) {
      evaluateMetric(i, nowMs, executor, outcomes);
    }
  }
  return outcomes;
}

std::vector<AutomationOutcome> AutomationController::setMode(
    AutomationMode mode, uint32_t nowMs,
    const AutomationActionExecutor& executor) {
  std::vector<AutomationOutcome> outcomes;
  if (mode == mode_) {
    return outcomes;
  }
  mode_ = mode;
  if (mode_ == AutomationMode::Automatic) {
    resetRuntime();
    evaluateCache(nowMs, executor, outcomes);
  }
  return outcomes;
}

void AutomationController::evaluateCache(
    uint32_t nowMs, const AutomationActionExecutor& executor,
    std::vector<AutomationOutcome>& outcomes) {
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    if (latestValid_[i].valid) {
      evaluateMetric(i, nowMs, executor, outcomes);
    }
  }
}

void AutomationController::evaluateMetric(
    std::size_t metricIndex, uint32_t nowMs,
    const AutomationActionExecutor& executor,
    std::vector<AutomationOutcome>& outcomes) {
  const Metric metric = static_cast<Metric>(metricIndex);
  const MetricReading& reading = latestValid_[metricIndex];
  if (!reading.valid) {
    return;
  }

  for (std::size_t ruleIndex = 0; ruleIndex < snapshot_.rules.size();
       ++ruleIndex) {
    const AutomationRule& rule = snapshot_.rules[ruleIndex];
    if (static_cast<std::size_t>(rule.metric) != metricIndex) {
      continue;
    }
    RuleRuntime& runtime = runtime_[ruleIndex];
    bool enter = false;
    bool keep = false;
    if (metric == Metric::Presence) {
      if (rule.op == AutomationOperator::Eq) {
        enter = reading.presence == rule.boolValue;
      } else if (rule.op == AutomationOperator::Ne) {
        enter = reading.presence != rule.boolValue;
      } else {
        continue;
      }
      keep = enter;
    } else {
      const double value = reading.number;
      switch (rule.op) {
        case AutomationOperator::Gt:
          enter = value > rule.value;
          keep = value > rule.value - rule.hysteresis;
          break;
        case AutomationOperator::Gte:
          enter = value >= rule.value;
          keep = value >= rule.value - rule.hysteresis;
          break;
        case AutomationOperator::Lt:
          enter = value < rule.value;
          keep = value < rule.value + rule.hysteresis;
          break;
        case AutomationOperator::Lte:
          enter = value <= rule.value;
          keep = value <= rule.value + rule.hysteresis;
          break;
        case AutomationOperator::Eq:
          enter = value == rule.value;
          keep = enter;
          break;
        case AutomationOperator::Ne:
          enter = value != rule.value;
          keep = enter;
          break;
      }
    }

    const bool condition = runtime.active ? keep : enter;
    if (condition == runtime.active) {
      continue;
    }
    runtime.active = condition;
    const AutomationEdge edge = condition ? AutomationEdge::Activated
                                          : AutomationEdge::Deactivated;
    const std::vector<AutomationAction>& actions =
        condition ? rule.onTrue : rule.onFalse;
    if (actions.empty()) {
      continue;
    }
    if (runtime.hasLastTriggered &&
        static_cast<uint32_t>(nowMs - runtime.lastTriggeredAtMs) <
            rule.cooldownMs) {
      continue;
    }
    runtime.hasLastTriggered = true;
    runtime.lastTriggeredAtMs = nowMs;

    AutomationOutcome outcome;
    outcome.ruleId = rule.ruleId;
    outcome.ruleVersion = rule.version;
    outcome.edge = edge;
    outcome.success = true;
    bool firstFailure = false;
    for (const AutomationAction& action : actions) {
      AutomationActionResult result;
      if (executor) {
        result = executor(action);
      } else {
        result.success = false;
        result.errorCode = kCommandExecutionFailedCode;
        result.errorMessage = "No local action executor is bound";
      }
      if (!result.success) {
        if (!firstFailure) {
          firstFailure = true;
          outcome.errorCode = result.errorCode.empty()
                                  ? kCommandExecutionFailedCode
                                  : result.errorCode;
          outcome.errorMessage = result.errorMessage.empty()
                                     ? "Automation action failed"
                                     : result.errorMessage;
        }
        outcome.success = false;
      }
    }
    outcomes.push_back(std::move(outcome));
  }
}

}  // namespace app
