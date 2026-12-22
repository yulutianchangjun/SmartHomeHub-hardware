#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace app {

// The five environmental metrics allowed by telemetry.schema.json. The order
// here is also the order used in generated telemetry data objects.
enum class Metric : std::size_t {
  Temperature = 0,
  Humidity = 1,
  Pressure = 2,
  Illuminance = 3,
  Presence = 4,
};

inline constexpr std::size_t kMetricCount = 5;

const char* metricName(Metric metric);
const char* metricUnit(Metric metric);

// A single metric sample. Numeric metrics use `number`, presence uses
// `presence`. Diagnostic strings are only consumed for sensor_fault events;
// they are never copied into telemetry payloads.
struct MetricReading {
  bool valid = false;
  double number = 0.0;
  bool presence = false;
  std::string faultCode;
  std::string faultMessage;
};

using SensorSnapshot = std::array<MetricReading, kMetricCount>;

MetricReading& readingFor(SensorSnapshot& snapshot, Metric metric);
const MetricReading& readingFor(const SensorSnapshot& snapshot, Metric metric);

SensorSnapshot makeInvalidSnapshot(
    const std::string& code = "SENSOR_NOT_READY",
    const std::string& message = "Sensor reading unavailable");

// True when `value` is finite and inside the metric's telemetry schema range.
bool isNumberInRange(Metric metric, double value);
bool isReadingValueValid(Metric metric, const MetricReading& reading);

void setInvalidReading(SensorSnapshot& snapshot, Metric metric,
                       const std::string& code, const std::string& message);
// Returns true when the sample is valid and retained. A non-finite or
// out-of-range value is stored as an invalid reading (no stale value).
bool setNumberReading(SensorSnapshot& snapshot, Metric metric, double value);
void setPresenceReading(SensorSnapshot& snapshot, bool present);

// Builders emit compact JSON matching the official schema (schemaVersion 1.0).
// buildTelemetryJson always emits all five metrics; every invalid reading has
// unit + valid=false and deliberately no value member.
std::string buildTelemetryJson(const std::string& messageId,
                               int64_t timestampMs,
                               const SensorSnapshot& snapshot);

// sensor_fault event bound to one metric. Missing/unsafe diagnostics are
// normalised so the payload still satisfies event.schema.json.
std::string buildSensorFaultJson(const std::string& messageId,
                                 int64_t timestampMs, Metric metric,
                                 const std::string& code,
                                 const std::string& message);

// config_applied event with top-level correlationId equal to the inbound
// config envelope.messageId. A failed decision includes the protocol-required
// error object with code CONFIG_APPLY_FAILED; a successful one omits it.
std::string buildConfigAppliedJson(const std::string& messageId,
                                   const std::string& correlationId,
                                   int64_t timestampMs,
                                   std::uint32_t configVersion, bool success,
                                   const std::string& errorMessage = "");

}  // namespace app
