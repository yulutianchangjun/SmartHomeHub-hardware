#include "app/Telemetry.hpp"

#include <ArduinoJson.h>

#include <cmath>
#include <cstring>

namespace app {
namespace {

constexpr const char* kFaultFallbackCode = "SENSOR_READ_FAILED";
constexpr const char* kFaultFallbackMessage = "Sensor reading unavailable";
constexpr const char* kConfigApplyFailedEventCode = "CONFIG_APPLY_FAILED";
constexpr const char* kConfigApplyFailedMessage = "Configuration could not be applied";

bool isValidFaultCode(const std::string& code) {
  if (code.size() < 3 || code.size() > 64) {
    return false;
  }
  if (code[0] < 'A' || code[0] > 'Z') {
    return false;
  }
  for (std::size_t i = 1; i < code.size(); ++i) {
    const char c = code[i];
    const bool uppercase = c >= 'A' && c <= 'Z';
    const bool digit = c >= '0' && c <= '9';
    if (!uppercase && !digit && c != '_') {
      return false;
    }
  }
  return true;
}

std::string clippedMessage(const std::string& message, const char* fallback) {
  if (message.empty()) {
    return std::string(fallback);
  }
  // Keep whole UTF-8 code points at the boundary. The truncation limit is
  // generous enough for every diagnostic literal emitted by this firmware.
  constexpr std::size_t kMaxBytes = 256;
  if (message.size() <= kMaxBytes) {
    return message;
  }
  std::size_t end = kMaxBytes;
  while (end > 0 && (static_cast<unsigned char>(message[end]) & 0xC0U) == 0x80U) {
    --end;
  }
  return message.substr(0, end);
}

double roundedValue(double value) { return std::round(value * 100.0) / 100.0; }

void putEnvelope(JsonObject root, const std::string& messageId,
                 int64_t timestampMs, const char* type) {
  root["schemaVersion"] = "1.0";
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

void normaliseSnapshot(SensorSnapshot& snapshot) {
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    const Metric metric = static_cast<Metric>(i);
    MetricReading& reading = snapshot[i];
    if (!reading.valid) {
      continue;
    }
    if (metric == Metric::Presence) {
      reading.number = 0.0;
      continue;
    }
    if (!std::isfinite(reading.number) ||
        !isNumberInRange(metric, reading.number)) {
      reading.valid = false;
      reading.faultCode = "SENSOR_OUT_OF_RANGE";
      reading.faultMessage = "Reading outside telemetry schema range";
    }
  }
}

}  // namespace

const char* metricName(Metric metric) {
  switch (metric) {
    case Metric::Temperature:
      return "temperature";
    case Metric::Humidity:
      return "humidity";
    case Metric::Pressure:
      return "pressure";
    case Metric::Illuminance:
      return "illuminance";
    case Metric::Presence:
      return "presence";
  }
  return "temperature";
}

const char* metricUnit(Metric metric) {
  switch (metric) {
    case Metric::Temperature:
      return "celsius";
    case Metric::Humidity:
      return "percent";
    case Metric::Pressure:
      return "hPa";
    case Metric::Illuminance:
      return "lux";
    case Metric::Presence:
      return "boolean";
  }
  return "celsius";
}

MetricReading& readingFor(SensorSnapshot& snapshot, Metric metric) {
  return snapshot[static_cast<std::size_t>(metric)];
}

const MetricReading& readingFor(const SensorSnapshot& snapshot, Metric metric) {
  return snapshot[static_cast<std::size_t>(metric)];
}

SensorSnapshot makeInvalidSnapshot(const std::string& code,
                                   const std::string& message) {
  SensorSnapshot snapshot{};
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    snapshot[i].valid = false;
    snapshot[i].faultCode = code;
    snapshot[i].faultMessage = message;
  }
  return snapshot;
}

bool isNumberInRange(Metric metric, double value) {
  if (!std::isfinite(value)) {
    return false;
  }
  switch (metric) {
    case Metric::Temperature:
      return value >= -40.0 && value <= 85.0;
    case Metric::Humidity:
      return value >= 0.0 && value <= 100.0;
    case Metric::Pressure:
      return value >= 300.0 && value <= 1100.0;
    case Metric::Illuminance:
      return value >= 0.0 && value <= 65535.0;
    case Metric::Presence:
      return false;
  }
  return false;
}

bool isReadingValueValid(Metric metric, const MetricReading& reading) {
  if (!reading.valid) {
    return false;
  }
  if (metric == Metric::Presence) {
    return true;
  }
  return isNumberInRange(metric, reading.number);
}

void setInvalidReading(SensorSnapshot& snapshot, Metric metric,
                       const std::string& code, const std::string& message) {
  MetricReading& reading = readingFor(snapshot, metric);
  reading.valid = false;
  reading.number = 0.0;
  reading.presence = false;
  reading.faultCode = code;
  reading.faultMessage = message;
}

bool setNumberReading(SensorSnapshot& snapshot, Metric metric, double value) {
  if (metric == Metric::Presence || !isNumberInRange(metric, value)) {
    setInvalidReading(snapshot, metric, "SENSOR_OUT_OF_RANGE",
                      "Reading outside telemetry schema range");
    return false;
  }
  MetricReading& reading = readingFor(snapshot, metric);
  reading.valid = true;
  reading.number = value;
  reading.presence = false;
  reading.faultCode.clear();
  reading.faultMessage.clear();
  return true;
}

void setPresenceReading(SensorSnapshot& snapshot, bool present) {
  MetricReading& reading = readingFor(snapshot, Metric::Presence);
  reading.valid = true;
  reading.number = 0.0;
  reading.presence = present;
  reading.faultCode.clear();
  reading.faultMessage.clear();
}

std::string buildTelemetryJson(const std::string& messageId,
                               int64_t timestampMs,
                               const SensorSnapshot& snapshot) {
  SensorSnapshot safe = snapshot;
  normaliseSnapshot(safe);

  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "telemetry");
  JsonObject data = root["data"].to<JsonObject>();
  for (std::size_t i = 0; i < kMetricCount; ++i) {
    const Metric metric = static_cast<Metric>(i);
    const MetricReading& reading = safe[i];
    JsonObject entry = data[metricName(metric)].to<JsonObject>();
    entry["unit"] = metricUnit(metric);
    const bool valid = isReadingValueValid(metric, reading);
    entry["valid"] = valid;
    if (!valid) {
      continue;
    }
    if (metric == Metric::Presence) {
      entry["value"] = reading.presence;
    } else {
      entry["value"] = roundedValue(reading.number);
    }
  }
  return serialize(doc);
}

std::string buildSensorFaultJson(const std::string& messageId,
                                 int64_t timestampMs, Metric metric,
                                 const std::string& code,
                                 const std::string& message) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "sensor_fault";
  data["severity"] = "WARN";
  data["metric"] = metricName(metric);
  data["code"] = isValidFaultCode(code) ? code : std::string(kFaultFallbackCode);
  data["message"] = clippedMessage(message, kFaultFallbackMessage);
  return serialize(doc);
}

std::string buildConfigAppliedJson(const std::string& messageId,
                                   const std::string& correlationId,
                                   int64_t timestampMs,
                                   std::uint32_t configVersion, bool success,
                                   const std::string& errorMessage) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  putEnvelope(root, messageId, timestampMs, "event");
  root["correlationId"] = correlationId;
  JsonObject data = root["data"].to<JsonObject>();
  data["eventType"] = "config_applied";
  data["severity"] = success ? "INFO" : "ERROR";
  data["configVersion"] = configVersion;
  data["success"] = success;
  if (!success) {
    JsonObject error = data["error"].to<JsonObject>();
    error["code"] = kConfigApplyFailedEventCode;
    error["message"] =
        clippedMessage(errorMessage, kConfigApplyFailedMessage);
  }
  return serialize(doc);
}

}  // namespace app
