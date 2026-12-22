#include "app/Protocol.hpp"

#include <ArduinoJson.h>

#include <array>
#include <cstring>
#include <string>

namespace app {
namespace {

void putEnvelope(JsonObject root,
                 const std::string& messageId,
                 int64_t timestampMs,
                 const char* type) {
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

bool isValidDeviceId(const std::string& deviceId) {
  if (deviceId.size() < 3 || deviceId.size() > 32) {
    return false;
  }
  for (std::size_t i = 0; i < deviceId.size(); ++i) {
    const char c = deviceId[i];
    const bool lowerOrDigit = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (i == 0) {
      if (!lowerOrDigit) {
        return false;
      }
    } else if (!lowerOrDigit && c != '-') {
      return false;
    }
  }
  return true;
}

bool isProtocolId(const std::string& value) {
  if (value.size() < 8 || value.size() > 64) {
    return false;
  }
  for (const char c : value) {
    const bool allowed = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                         c == ':' || c == '-';
    if (!allowed) {
      return false;
    }
  }
  return true;
}

bool isRetainedChannel(PublishChannel channel) {
  return channel == PublishChannel::State || channel == PublishChannel::Availability;
}

std::string formatUuidV4(const std::uint8_t bytes[16]) {
  std::array<std::uint8_t, 16> b{};
  std::memcpy(b.data(), bytes, b.size());
  b[6] = static_cast<std::uint8_t>((b[6] & 0x0fU) | 0x40U);
  b[8] = static_cast<std::uint8_t>((b[8] & 0x3fU) | 0x80U);
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(36);
  for (std::size_t i = 0; i < b.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      out.push_back('-');
    }
    out.push_back(kHex[(b[i] >> 4) & 0x0fU]);
    out.push_back(kHex[b[i] & 0x0fU]);
  }
  return out;
}

Topics::Topics(std::string deviceId) : deviceId_(std::move(deviceId)) {}

std::string Topics::prefix() const {
  return "smarthome/v1/devices/" + deviceId_;
}

std::string Topics::command() const { return prefix() + "/command"; }
std::string Topics::commandAck() const { return prefix() + "/command/ack"; }
std::string Topics::commandResult() const { return prefix() + "/command/result"; }
std::string Topics::state() const { return prefix() + "/state"; }
std::string Topics::event() const { return prefix() + "/event"; }
std::string Topics::availability() const { return prefix() + "/availability"; }
std::string Topics::config() const { return prefix() + "/config"; }
std::string Topics::automation() const { return prefix() + "/automation"; }
std::string Topics::telemetryEnvironment() const {
  return prefix() + "/telemetry/environment";
}
std::string Topics::clientId() const { return "device-" + deviceId_; }

std::string Topics::topicFor(PublishChannel channel) const {
  switch (channel) {
    case PublishChannel::CommandAck:
      return commandAck();
    case PublishChannel::CommandResult:
      return commandResult();
    case PublishChannel::State:
      return state();
    case PublishChannel::Availability:
      return availability();
    case PublishChannel::Event:
      return event();
    case PublishChannel::Telemetry:
      return telemetryEnvironment();
  }
  return event();
}

std::string buildAvailabilityJson(const std::string& messageId,
                                  int64_t timestampMs,
                                  bool online,
                                  const std::string& reason) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "availability");
  JsonObject data = root["data"].to<JsonObject>();
  data["online"] = online;
  data["reason"] = reason;
  return serialize(doc);
}

std::string buildStateJson(const std::string& messageId,
                           int64_t timestampMs,
                           const DeviceState& state) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "state");
  JsonObject data = root["data"].to<JsonObject>();

  JsonObject fan = data["fan"].to<JsonObject>();
  fan["power"] = state.fanPower;

  JsonObject light = data["ambient_light"].to<JsonObject>();
  light["power"] = state.ambientPower;
  light["brightness"] = state.ambientBrightness;
  JsonObject color = light["color"].to<JsonObject>();
  color["r"] = state.ambientRed;
  color["g"] = state.ambientGreen;
  color["b"] = state.ambientBlue;

  JsonObject buzzer = data["buzzer"].to<JsonObject>();
  buzzer["power"] = state.buzzerPower;

  JsonObject display = data["display"].to<JsonObject>();
  display["power"] = state.displayPower;

  data["mode"] = state.mode;
  return serialize(doc);
}

std::string buildCommandAckAcceptedJson(const std::string& messageId,
                                        const std::string& commandId,
                                        int64_t timestampMs) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "command_ack");
  root["correlationId"] = commandId;
  JsonObject data = root["data"].to<JsonObject>();
  data["accepted"] = true;
  data["reason"] = nullptr;
  data["stage"] = "received";
  data["code"] = nullptr;
  return serialize(doc);
}

std::string buildCommandAckRejectedJson(const std::string& messageId,
                                        const std::string& commandId,
                                        int64_t timestampMs,
                                        const std::string& code,
                                        const std::string& reason) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "command_ack");
  root["correlationId"] = commandId;
  JsonObject data = root["data"].to<JsonObject>();
  data["accepted"] = false;
  data["reason"] = reason;
  data["stage"] = "received";
  data["code"] = code;
  return serialize(doc);
}

std::string buildCommandResultSuccessJson(const std::string& messageId,
                                          const std::string& commandId,
                                          int64_t timestampMs,
                                          bool fanPower) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "command_result");
  root["correlationId"] = commandId;
  JsonObject data = root["data"].to<JsonObject>();
  data["component"] = "fan";
  data["action"] = "setPower";
  data["success"] = true;
  JsonObject state = data["state"].to<JsonObject>();
  state["power"] = fanPower;
  data["error"] = nullptr;
  return serialize(doc);
}

std::string buildCommandResultFailureJson(const std::string& messageId,
                                          const std::string& commandId,
                                          int64_t timestampMs,
                                          const std::string& code,
                                          const std::string& message) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "command_result");
  root["correlationId"] = commandId;
  JsonObject data = root["data"].to<JsonObject>();
  data["component"] = "fan";
  data["action"] = "setPower";
  data["success"] = false;
  data["state"] = nullptr;
  JsonObject error = data["error"].to<JsonObject>();
  error["code"] = code;
  error["message"] = message;
  return serialize(doc);
}

std::string buildHeartbeatJson(const std::string& messageId,
                               int64_t timestampMs,
                               std::uint64_t uptimeMs) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "heartbeat";
  data["severity"] = "INFO";
  data["uptimeMs"] = uptimeMs;
  return serialize(doc);
}

std::string buildDeviceBootJson(const std::string& messageId,
                                int64_t timestampMs,
                                const std::string& bootId,
                                const std::string& firmwareVersion) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "device_boot";
  data["severity"] = "INFO";
  data["bootId"] = bootId;
  data["firmwareVersion"] = firmwareVersion;
  return serialize(doc);
}

}  // namespace app
