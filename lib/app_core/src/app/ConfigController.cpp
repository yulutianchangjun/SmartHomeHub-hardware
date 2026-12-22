#include "app/ConfigController.hpp"

#include <ArduinoJson.h>

#include <cstring>
#include <initializer_list>
#include <limits>
#include <utility>

#include "app/Protocol.hpp"

namespace app {
namespace {

bool hasOnlyKeys(JsonObject object, std::initializer_list<const char*> allowed) {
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

// Like the command parser: only JSON integer variants (not floats or booleans).
bool readInt64(JsonVariant value, std::int64_t& out) {
  if (!value.is<std::int64_t>() || value.is<bool>()) {
    return false;
  }
  out = value.as<std::int64_t>();
  return true;
}

std::uint32_t fallbackReportedVersion(const RuntimeConfig& current) {
  return current.appliedVersion >= 1 ? current.appliedVersion : 1;
}

ConfigDecision failure(const RuntimeConfig& current, std::uint32_t version,
                       const std::string& message) {
  ConfigDecision decision;
  decision.acknowledge = true;
  decision.success = false;
  decision.changed = false;
  decision.reportedVersion = version;
  decision.current = current;
  decision.errorCode = kConfigApplyFailedCode;
  decision.errorMessage = message;
  return decision;
}

}  // namespace

bool isRuntimeConfigValid(const RuntimeConfig& config) {
  return config.telemetryIntervalMs >= kMinTelemetryIntervalMs &&
         config.telemetryIntervalMs <= kMaxTelemetryIntervalMs &&
         config.heartbeatIntervalMs >= kMinHeartbeatIntervalMs &&
         config.heartbeatIntervalMs <= kMaxHeartbeatIntervalMs;
}

ConfigController::ConfigController(RuntimeConfig restored, PersistFn persist)
    : current_(restored), persist_(std::move(persist)) {}

ConfigDecision ConfigController::accept(const std::string& payload) {
  ConfigDecision rejected{};
  rejected.acknowledge = false;
  rejected.current = current_;

  if (payload.empty() || payload.size() > kMaxPayloadBytes) {
    return rejected;
  }

  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload);
  if (error || !doc.is<JsonObject>()) {
    return rejected;
  }
  JsonObject root = doc.as<JsonObject>();

  // Without a valid envelope messageId an acknowledgement cannot be correlated
  // to the config, so the message is ignored rather than guessed at.
  std::string messageId;
  if (!readString(root["messageId"], messageId) || !isProtocolId(messageId)) {
    return rejected;
  }

  // Best-effort candidate version extraction for the failure acknowledgement.
  bool candidateValid = false;
  std::uint32_t candidateVersion = 0;
  if (root["data"].is<JsonObject>()) {
    const JsonVariant versionValue = root["data"]["configVersion"];
    std::int64_t candidate = 0;
    if (readInt64(versionValue, candidate) && candidate >= 1 &&
        candidate <= static_cast<std::int64_t>(
                            std::numeric_limits<std::uint32_t>::max())) {
      candidateValid = true;
      candidateVersion = static_cast<std::uint32_t>(candidate);
    }
  }
  const std::uint32_t failureVersion =
      candidateValid ? candidateVersion : fallbackReportedVersion(current_);

  // Strict envelope validation. Fields not allowed by envelope.schema.json are
  // rejected. correlationId is optional on inbound messages but must be a
  // protocol id when present.
  if (!hasOnlyKeys(root, {"schemaVersion", "messageId", "correlationId",
                          "timestamp", "source", "type", "data"})) {
    return failure(current_, failureVersion,
                   "Invalid config envelope: unknown field");
  }
  std::string schemaVersion;
  if (!readString(root["schemaVersion"], schemaVersion) ||
      schemaVersion != kSchemaVersion) {
    return failure(current_, failureVersion,
                   "Invalid config envelope: schemaVersion must be 1.0");
  }
  std::int64_t timestamp = 0;
  if (!readInt64(root["timestamp"], timestamp) ||
      timestamp < kMinEpochMs) {
    return failure(current_, failureVersion,
                   "Invalid config envelope: invalid timestamp");
  }
  if (root["correlationId"].is<JsonVariant>() &&
      !root["correlationId"].isNull()) {
    std::string correlationId;
    if (!readString(root["correlationId"], correlationId) ||
        !isProtocolId(correlationId)) {
      return failure(current_, failureVersion,
                     "Invalid config envelope: invalid correlationId");
    }
  }
  std::string source;
  std::string type;
  if (!readString(root["source"], source) || source != "backend") {
    return failure(current_, failureVersion,
                   "Invalid config envelope: source must be backend");
  }
  if (!readString(root["type"], type) || type != "config") {
    return failure(current_, failureVersion,
                   "Invalid config envelope: type must be config");
  }
  if (!root["data"].is<JsonObject>()) {
    return failure(current_, failureVersion,
                   "Invalid config payload: data must be an object");
  }
  JsonObject data = root["data"].as<JsonObject>();

  if (!candidateValid) {
    return failure(current_, failureVersion,
                   "Invalid config payload: configVersion must be an integer >= 1");
  }

  // Only a strictly newer version is validated/applied. Equal or older
  // retained snapshots are acknowledged with the currently applied version
  // and never touch NVS or running values.
  if (candidateVersion <= current_.appliedVersion) {
    ConfigDecision decision;
    decision.acknowledge = true;
    decision.success = true;
    decision.changed = false;
    decision.reportedVersion = current_.appliedVersion;
    decision.current = current_;
    return decision;
  }

  if (!hasOnlyKeys(data, {"configVersion", "telemetryIntervalMs",
                          "heartbeatIntervalMs"})) {
    return failure(current_, candidateVersion,
                   "Invalid config payload: unknown field");
  }

  std::int64_t telemetryInterval = 0;
  std::int64_t heartbeatInterval = 0;
  if (!readInt64(data["telemetryIntervalMs"], telemetryInterval)) {
    return failure(current_, candidateVersion,
                   "Invalid config payload: telemetryIntervalMs must be an integer");
  }
  if (!readInt64(data["heartbeatIntervalMs"], heartbeatInterval)) {
    return failure(current_, candidateVersion,
                   "Invalid config payload: heartbeatIntervalMs must be an integer");
  }
  if (telemetryInterval < kMinTelemetryIntervalMs ||
      telemetryInterval > kMaxTelemetryIntervalMs) {
    return failure(
        current_, candidateVersion,
        "Invalid config payload: telemetryIntervalMs must be 2000..3600000");
  }
  if (heartbeatInterval < kMinHeartbeatIntervalMs ||
      heartbeatInterval > kMaxHeartbeatIntervalMs) {
    return failure(
        current_, candidateVersion,
        "Invalid config payload: heartbeatIntervalMs must be 5000..600000");
  }

  RuntimeConfig next = current_;
  next.appliedVersion = candidateVersion;
  next.telemetryIntervalMs = static_cast<std::uint32_t>(telemetryInterval);
  next.heartbeatIntervalMs = static_cast<std::uint32_t>(heartbeatInterval);
  if (!isRuntimeConfigValid(next)) {
    return failure(current_, candidateVersion,
                   "Invalid config payload: runtime validation failed");
  }

  if (!persist_ || !persist_(next)) {
    return failure(current_, candidateVersion,
                   "Failed to persist configuration to NVS");
  }

  // Commit only after persistence reported success.
  current_ = next;
  ConfigDecision decision;
  decision.acknowledge = true;
  decision.success = true;
  decision.changed = true;
  decision.reportedVersion = candidateVersion;
  decision.current = current_;
  return decision;
}

}  // namespace app
