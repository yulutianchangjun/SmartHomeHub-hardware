#include <unity.h>

#include <ArduinoJson.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "app/ConfigController.hpp"
#include "app/Protocol.hpp"
#include "app/SensorMath.hpp"
#include "app/Telemetry.hpp"
#include "app/TelemetryRuntime.hpp"

namespace {

constexpr int64_t kNow = 1797865800000LL;
constexpr const char* kTelemetryId = "esp32-11111111-1111-4111-8111-111111111111";
constexpr const char* kEventId = "esp32-22222222-2222-4222-8222-222222222222";
constexpr const char* kConfigMessageId = "cfg-msg-0001";
constexpr const char* kCorrelationId = "corr-0001";

std::ofstream& phase3Samples() {
  static bool opened = false;
  static std::ofstream stream;
  if (!opened) {
    std::error_code error;
    std::filesystem::create_directories(".pio/schema-validation", error);
    stream.open(".pio/schema-validation/phase3.jsonl", std::ios::out | std::ios::trunc);
    opened = true;
  }
  return stream;
}

void recordSchemaSample(const char* schema, const std::string& payload) {
  std::ofstream& stream = phase3Samples();
  if (stream) {
    stream << "{\"schema\":\"" << schema << "\",\"payload\":" << payload << "}\n";
    stream.flush();
  }
}

JsonDocument parse(const std::string& json) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, json);
  TEST_ASSERT_FALSE_MESSAGE(error, error.c_str());
  TEST_ASSERT_TRUE(doc.is<JsonObject>());
  return doc;
}

std::string replaceFirst(std::string text, const std::string& from, const std::string& to) {
  const std::size_t at = text.find(from);
  TEST_ASSERT_TRUE_MESSAGE(at != std::string::npos, from.c_str());
  text.replace(at, from.size(), to);
  return text;
}

std::string configData(uint32_t version, const std::string& telemetry,
                       const std::string& heartbeat) {
  return "{\"configVersion\":" + std::to_string(version) +
         ",\"telemetryIntervalMs\":" + telemetry +
         ",\"heartbeatIntervalMs\":" + heartbeat + "}";
}

std::string configEnvelope(const std::string& data,
                           const std::string& messageId = kConfigMessageId) {
  return "{\"schemaVersion\":\"1.0\",\"messageId\":\"" + messageId +
         "\",\"correlationId\":\"" + kCorrelationId + "\",\"timestamp\":" +
         std::to_string(kNow) +
         ",\"source\":\"backend\",\"type\":\"config\",\"data\":" + data + "}";
}

std::string validConfig(uint32_t version, uint32_t telemetry, uint32_t heartbeat) {
  return configEnvelope(configData(version, std::to_string(telemetry),
                                   std::to_string(heartbeat)));
}

void putU16(std::uint8_t* out, std::uint16_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xFFU);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
}

void test_metric_ranges_and_invalid_readings() {
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Temperature, -40.0));
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Temperature, 85.0));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Temperature, 85.001));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Temperature, -40.001));
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Humidity, 100.0));
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Pressure, 300.0));
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Pressure, 1100.0));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Pressure, 1100.01));
  TEST_ASSERT_TRUE(app::isNumberInRange(app::Metric::Illuminance, 65535.0));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Illuminance, 65536.0));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Presence, 0.0));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Humidity,
                                         std::numeric_limits<double>::quiet_NaN()));
  TEST_ASSERT_FALSE(app::isNumberInRange(app::Metric::Humidity,
                                         std::numeric_limits<double>::infinity()));

  app::SensorSnapshot snapshot = app::makeInvalidSnapshot("SENSOR_BUS_ERROR", "I2C error");
  TEST_ASSERT_TRUE(app::setNumberReading(snapshot, app::Metric::Temperature, 23.0));
  // Attempt to update humidity with an invalid sample must clear the old
  // reading, rather than leaving the previous valid number in place.
  snapshot[1].valid = true;
  snapshot[1].number = 55.0;
  TEST_ASSERT_FALSE(app::setNumberReading(snapshot, app::Metric::Humidity,
                                          std::numeric_limits<double>::quiet_NaN()));
  TEST_ASSERT_FALSE(snapshot[1].valid);
  TEST_ASSERT_FALSE(app::setNumberReading(snapshot, app::Metric::Pressure, 1200.0));
  TEST_ASSERT_FALSE(snapshot[2].valid);
  TEST_ASSERT_TRUE(snapshot[0].valid);
  TEST_ASSERT_EQUAL_STRING("SENSOR_OUT_OF_RANGE", snapshot[2].faultCode.c_str());

  app::setPresenceReading(snapshot, true);
  const std::string json = app::buildTelemetryJson(kTelemetryId, kNow, snapshot);
  JsonDocument doc = parse(json);
  JsonObject data = doc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_UINT(5, static_cast<unsigned>(data.size()));
  TEST_ASSERT_TRUE(data["temperature"]["valid"].as<bool>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.0f, data["temperature"]["value"].as<float>());
  TEST_ASSERT_EQUAL_STRING("celsius", data["temperature"]["unit"].as<const char*>());
  TEST_ASSERT_FALSE(data["humidity"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(data["humidity"]["value"].isNull());
  TEST_ASSERT_EQUAL_STRING("percent", data["humidity"]["unit"].as<const char*>());
  TEST_ASSERT_FALSE(data["pressure"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(data["pressure"]["value"].isNull());
  TEST_ASSERT_TRUE(data["illuminance"]["valid"].as<bool>() == false);
  TEST_ASSERT_TRUE(data["presence"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(data["presence"]["value"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("boolean", data["presence"]["unit"].as<const char*>());
  recordSchemaSample("telemetry", json);
}

void test_telemetry_payload_shape_and_units() {
  app::SensorSnapshot snapshot = app::makeInvalidSnapshot();
  TEST_ASSERT_TRUE(app::setNumberReading(snapshot, app::Metric::Temperature, 23.456));
  TEST_ASSERT_TRUE(app::setNumberReading(snapshot, app::Metric::Humidity, 50.04));
  TEST_ASSERT_TRUE(app::setNumberReading(snapshot, app::Metric::Pressure, 1006.5326));
  TEST_ASSERT_TRUE(app::setNumberReading(snapshot, app::Metric::Illuminance, 321.7));
  app::setPresenceReading(snapshot, false);

  const std::string json = app::buildTelemetryJson(kTelemetryId, kNow, snapshot);
  JsonDocument doc = parse(json);
  TEST_ASSERT_EQUAL_STRING("1.0", doc["schemaVersion"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(kTelemetryId, doc["messageId"].as<const char*>());
  TEST_ASSERT_EQUAL_INT64(kNow, doc["timestamp"].as<int64_t>());
  TEST_ASSERT_EQUAL_STRING("esp32", doc["source"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("telemetry", doc["type"].as<const char*>());
  TEST_ASSERT_TRUE(doc["correlationId"].isNull());

  JsonObject data = doc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_UINT(5, static_cast<unsigned>(data.size()));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.46f, data["temperature"]["value"].as<float>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 50.04f, data["humidity"]["value"].as<float>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1006.53f, data["pressure"]["value"].as<float>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 321.7f, data["illuminance"]["value"].as<float>());
  TEST_ASSERT_FALSE(data["presence"]["value"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("celsius", data["temperature"]["unit"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("percent", data["humidity"]["unit"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("hPa", data["pressure"]["unit"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("lux", data["illuminance"]["unit"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("boolean", data["presence"]["unit"].as<const char*>());
  for (const char* name : {"temperature", "humidity", "pressure", "illuminance", "presence"}) {
    TEST_ASSERT_TRUE(data[name]["valid"].as<bool>());
  }
  recordSchemaSample("telemetry", json);

  // A reading object can be corrupt in memory: the builder must never emit an
  // out-of-range number or NaN as a "valid" value.
  app::SensorSnapshot bad = app::makeInvalidSnapshot();
  bad[0].valid = true;
  bad[0].number = std::numeric_limits<double>::quiet_NaN();
  bad[1].valid = true;
  bad[1].number = 1000.0;
  const std::string normalized = app::buildTelemetryJson(kTelemetryId, kNow, bad);
  JsonDocument normalizedDoc = parse(normalized);
  TEST_ASSERT_FALSE(normalizedDoc["data"]["temperature"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(normalizedDoc["data"]["temperature"]["value"].isNull());
  TEST_ASSERT_FALSE(normalizedDoc["data"]["humidity"]["valid"].as<bool>());
  TEST_ASSERT_TRUE(normalizedDoc["data"]["humidity"]["value"].isNull());
  TEST_ASSERT_EQUAL_STRING("lux", normalizedDoc["data"]["illuminance"]["unit"].as<const char*>());
}

void test_sensor_fault_event_and_diagnostic_sanitizing() {
  const std::string json = app::buildSensorFaultJson(
      kEventId, kNow, app::Metric::Humidity, "SENSOR_TIMEOUT", "AHT20 read timed out");
  JsonDocument doc = parse(json);
  TEST_ASSERT_EQUAL_STRING("1.0", doc["schemaVersion"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(kEventId, doc["messageId"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("esp32", doc["source"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("event", doc["type"].as<const char*>());
  TEST_ASSERT_TRUE(doc["correlationId"].isNull());
  JsonObject data = doc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_STRING("sensor_fault", data["eventType"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("WARN", data["severity"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("humidity", data["metric"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("SENSOR_TIMEOUT", data["code"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("AHT20 read timed out", data["message"].as<const char*>());
  recordSchemaSample("event", json);

  const std::string bad = app::buildSensorFaultJson(
      kEventId, kNow, app::Metric::Pressure, "bad-code", std::string(300, 'x'));
  JsonDocument badDoc = parse(bad);
  JsonObject badData = badDoc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_STRING("SENSOR_READ_FAILED", badData["code"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT(256, static_cast<unsigned>(badData["message"].as<std::string>().size()));
}

void test_config_applied_payload_shapes_success_and_failure() {
  const std::string good = app::buildConfigAppliedJson(
      kEventId, kConfigMessageId, kNow, 3, true);
  JsonDocument doc = parse(good);
  TEST_ASSERT_EQUAL_STRING("event", doc["type"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("esp32", doc["source"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(kConfigMessageId, doc["correlationId"].as<const char*>());
  JsonObject data = doc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_STRING("config_applied", data["eventType"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("INFO", data["severity"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT32(3, data["configVersion"].as<std::uint32_t>());
  TEST_ASSERT_TRUE(data["success"].as<bool>());
  TEST_ASSERT_TRUE(data["error"].isNull());
  recordSchemaSample("event", good);

  const std::string failed = app::buildConfigAppliedJson(
      kEventId, kConfigMessageId, kNow, 9, false,
      "Invalid config payload: telemetryIntervalMs must be 2000..3600000");
  JsonDocument failedDoc = parse(failed);
  TEST_ASSERT_EQUAL_STRING(kConfigMessageId,
                            failedDoc["correlationId"].as<const char*>());
  JsonObject failedData = failedDoc["data"].as<JsonObject>();
  TEST_ASSERT_EQUAL_STRING("config_applied", failedData["eventType"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("ERROR", failedData["severity"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT32(9, failedData["configVersion"].as<std::uint32_t>());
  TEST_ASSERT_FALSE(failedData["success"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("CONFIG_APPLY_FAILED",
                           failedData["error"]["code"].as<const char*>());
  TEST_ASSERT_FALSE(failedData["error"]["message"].as<std::string>().empty());
  recordSchemaSample("event", failed);
}

void test_telemetry_topic_and_retention() {
  app::Topics topics("phase3-node");
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/phase3-node/telemetry/environment",
                           topics.telemetryEnvironment().c_str());
  TEST_ASSERT_EQUAL_STRING(topics.telemetryEnvironment().c_str(),
                           topics.topicFor(app::PublishChannel::Telemetry).c_str());
  TEST_ASSERT_FALSE(app::isRetainedChannel(app::PublishChannel::Telemetry));
  TEST_ASSERT_TRUE(app::isRetainedChannel(app::PublishChannel::State));
  TEST_ASSERT_TRUE(app::isRetainedChannel(app::PublishChannel::Availability));
  TEST_ASSERT_FALSE(app::isRetainedChannel(app::PublishChannel::Event));
}

void test_aht20_crc_status_and_conversion() {
  std::uint8_t frame[7] = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00, 0x4E};
  TEST_ASSERT_EQUAL_UINT8(0x4E, app::aht20Crc8(frame, 6));
  double temperature = 0.0;
  double humidity = 0.0;
  TEST_ASSERT_TRUE(app::decodeAht20Frame(frame, temperature, humidity));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, static_cast<float>(temperature));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, static_cast<float>(humidity));

  std::uint8_t corrupted[7];
  std::memcpy(corrupted, frame, sizeof(corrupted));
  corrupted[2] ^= 0x01;
  TEST_ASSERT_FALSE(app::decodeAht20Frame(corrupted, temperature, humidity));

  std::uint8_t busy[7];
  std::memcpy(busy, frame, sizeof(busy));
  busy[0] |= 0x80;
  busy[6] = app::aht20Crc8(busy, 6);
  TEST_ASSERT_FALSE(app::decodeAht20Frame(busy, temperature, humidity));

  std::uint8_t uncalibrated[7];
  std::memcpy(uncalibrated, frame, sizeof(uncalibrated));
  uncalibrated[0] &= static_cast<std::uint8_t>(~0x08U);
  uncalibrated[6] = app::aht20Crc8(uncalibrated, 6);
  TEST_ASSERT_FALSE(app::decodeAht20Frame(uncalibrated, temperature, humidity));
}

void test_bmp280_calibration_and_pressure_compensation() {
  // Bosch BMP280 datasheet reference sample (the BMP280 sample uses P5=140
  // and P6=-7; other BME280 examples in the wild use different coefficients).
  app::Bmp280Calibration sample;
  sample.digT1 = 27504;
  sample.digT2 = 26435;
  sample.digT3 = -1000;
  sample.digP1 = 36477;
  sample.digP2 = -10685;
  sample.digP3 = 3024;
  sample.digP4 = 2855;
  sample.digP5 = 140;
  sample.digP6 = -7;
  sample.digP7 = 15500;
  sample.digP8 = -14600;
  sample.digP9 = 6000;

  std::uint8_t raw[24] = {};
  putU16(raw + 0, sample.digT1);
  putU16(raw + 2, static_cast<std::uint16_t>(sample.digT2));
  putU16(raw + 4, static_cast<std::uint16_t>(sample.digT3));
  putU16(raw + 6, sample.digP1);
  putU16(raw + 8, static_cast<std::uint16_t>(sample.digP2));
  putU16(raw + 10, static_cast<std::uint16_t>(sample.digP3));
  putU16(raw + 12, static_cast<std::uint16_t>(sample.digP4));
  putU16(raw + 14, static_cast<std::uint16_t>(sample.digP5));
  putU16(raw + 16, static_cast<std::uint16_t>(sample.digP6));
  putU16(raw + 18, static_cast<std::uint16_t>(sample.digP7));
  putU16(raw + 20, static_cast<std::uint16_t>(sample.digP8));
  putU16(raw + 22, static_cast<std::uint16_t>(sample.digP9));

  app::Bmp280Calibration parsed;
  TEST_ASSERT_TRUE(app::parseBmp280Calibration(raw, parsed));
  TEST_ASSERT_EQUAL_UINT16(27504, parsed.digT1);
  TEST_ASSERT_EQUAL_INT16(26435, parsed.digT2);
  TEST_ASSERT_EQUAL_INT16(-1000, parsed.digT3);
  TEST_ASSERT_EQUAL_UINT16(36477, parsed.digP1);
  TEST_ASSERT_EQUAL_INT16(-10685, parsed.digP2);
  TEST_ASSERT_EQUAL_INT16(140, parsed.digP5);
  TEST_ASSERT_EQUAL_INT16(-7, parsed.digP6);
  TEST_ASSERT_EQUAL_INT16(-14600, parsed.digP8);
  TEST_ASSERT_EQUAL_INT16(6000, parsed.digP9);

  double pressure = 0.0;
  TEST_ASSERT_TRUE(app::compensateBmp280PressureHpa(parsed, 519888, 415148, pressure));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1006.5327f, static_cast<float>(pressure));

  app::Bmp280Calibration degenerate = parsed;
  degenerate.digP1 = 0;
  // Explicitly verify the zero-P1 guard in the formula.
  TEST_ASSERT_FALSE(app::compensateBmp280PressureHpa(degenerate, 519888, 415148,
                                                     pressure));

  const std::uint8_t burst[6] = {0xF1, 0x23, 0x40, 0x7E, 0xC0, 0x00};
  std::int32_t adcPressure = 0;
  std::int32_t adcTemperature = 0;
  TEST_ASSERT_TRUE(app::parseBmp280RawFrame(burst, adcPressure, adcTemperature));
  TEST_ASSERT_EQUAL_INT32(987700, adcPressure);
  TEST_ASSERT_EQUAL_INT32(519168, adcTemperature);
}

void test_bh1750_conversion() {
  TEST_ASSERT_TRUE(std::fabs(app::bh1750LuxFromRaw(1200) - 1000.0) < 0.0001);
  TEST_ASSERT_TRUE(std::fabs(app::bh1750LuxFromRaw(0) - 0.0) < 0.0001);
  TEST_ASSERT_TRUE(std::fabs(app::bh1750LuxFromRaw(65535) - 54612.5) < 0.001);
}

void test_telemetry_scheduler_is_wrap_safe_and_has_no_catch_up() {
  app::TelemetryScheduler scheduler(5000, 1000);
  TEST_ASSERT_FALSE(scheduler.due(5999));
  TEST_ASSERT_TRUE(scheduler.due(6000));
  // A late mark anchors the next slot at the actual start: missed slots are
  // not queued or emitted back-to-back.
  scheduler.markStarted(7100);
  TEST_ASSERT_FALSE(scheduler.due(12000));
  TEST_ASSERT_TRUE(scheduler.due(12100));
  scheduler.setIntervalMs(2000);
  TEST_ASSERT_EQUAL_UINT32(2000, scheduler.intervalMs());
  TEST_ASSERT_TRUE(scheduler.due(9100));

  app::TelemetryScheduler wrapped(2000, 0xFFFFFF00U);
  TEST_ASSERT_FALSE(wrapped.due(1743));
  TEST_ASSERT_TRUE(wrapped.due(1744));
  wrapped.reset(500);
  TEST_ASSERT_FALSE(wrapped.due(2499));
  TEST_ASSERT_TRUE(wrapped.due(2500));
}

void test_sensor_fault_limiter_is_per_metric_and_rate_limited() {
  app::SensorFaultLimiter limiter;
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Temperature, 1000));
  limiter.mark(app::Metric::Temperature, 1000);
  TEST_ASSERT_FALSE(limiter.isAllowed(app::Metric::Temperature, 30999));
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Temperature, 31000));
  limiter.mark(app::Metric::Temperature, 31000);
  TEST_ASSERT_FALSE(limiter.isAllowed(app::Metric::Temperature, 60999));
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Temperature, 61000));

  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Humidity, 1000));
  limiter.mark(app::Metric::Humidity, 1000);
  TEST_ASSERT_FALSE(limiter.isAllowed(app::Metric::Humidity, 30999));
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Humidity, 31000));
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Pressure, 1000));
  // A read-only isAllowed() probe must not consume the window.
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Pressure, 1000));
  limiter.reset();
  TEST_ASSERT_TRUE(limiter.isAllowed(app::Metric::Temperature, 5000));
}

void test_config_controller_applies_newer_version_and_persists() {
  std::vector<app::RuntimeConfig> writes;
  app::ConfigController controller({}, [&](const app::RuntimeConfig& next) {
    writes.push_back(next);
    return true;
  });
  const app::ConfigDecision decision =
      controller.accept(validConfig(3, 10000, 30000));
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_TRUE(decision.changed);
  TEST_ASSERT_EQUAL_UINT32(3, decision.reportedVersion);
  TEST_ASSERT_EQUAL_UINT32(3, controller.current().appliedVersion);
  TEST_ASSERT_EQUAL_UINT32(10000, controller.current().telemetryIntervalMs);
  TEST_ASSERT_EQUAL_UINT32(30000, controller.current().heartbeatIntervalMs);
  TEST_ASSERT_EQUAL_UINT(1, static_cast<unsigned>(writes.size()));
  TEST_ASSERT_EQUAL_UINT32(3, writes[0].appliedVersion);

  // The lowest and highest allowed values are accepted.
  const app::ConfigDecision minDecision =
      controller.accept(validConfig(4, 2000, 5000));
  TEST_ASSERT_TRUE(minDecision.success);
  TEST_ASSERT_EQUAL_UINT32(4, controller.current().appliedVersion);
  const app::ConfigDecision maxDecision =
      controller.accept(validConfig(5, 3600000, 600000));
  TEST_ASSERT_TRUE(maxDecision.success);
  TEST_ASSERT_EQUAL_UINT32(5, controller.current().appliedVersion);
  TEST_ASSERT_EQUAL_UINT32(3600000, controller.current().telemetryIntervalMs);
  TEST_ASSERT_EQUAL_UINT32(600000, controller.current().heartbeatIntervalMs);
  TEST_ASSERT_EQUAL_UINT(3, static_cast<unsigned>(writes.size()));
}

void test_config_controller_duplicate_and_lower_versions_are_noops() {
  std::vector<app::RuntimeConfig> writes;
  const app::RuntimeConfig restored{5, 12000, 45000};
  app::ConfigController controller(restored, [&](const app::RuntimeConfig& next) {
    writes.push_back(next);
    return true;
  });

  const app::ConfigDecision equal = controller.accept(validConfig(5, 25000, 50000));
  TEST_ASSERT_TRUE(equal.acknowledge);
  TEST_ASSERT_TRUE(equal.success);
  TEST_ASSERT_FALSE(equal.changed);
  TEST_ASSERT_EQUAL_UINT32(5, equal.reportedVersion);
  TEST_ASSERT_EQUAL_UINT32(12000, controller.current().telemetryIntervalMs);
  TEST_ASSERT_EQUAL_UINT32(45000, controller.current().heartbeatIntervalMs);
  TEST_ASSERT_EQUAL_UINT(0, static_cast<unsigned>(writes.size()));

  const app::ConfigDecision lower = controller.accept(validConfig(2, 10000, 30000));
  TEST_ASSERT_TRUE(lower.success);
  TEST_ASSERT_FALSE(lower.changed);
  TEST_ASSERT_EQUAL_UINT32(5, lower.reportedVersion);
  TEST_ASSERT_TRUE(writes.empty());

  // Per protocol, versions that are not newer are not even re-validated:
  // a retained older snapshot with otherwise invalid fields is still a
  // successful no-op that reports the currently applied version.
  const app::ConfigDecision staleInvalid =
      controller.accept(validConfig(4, 1, 1));
  TEST_ASSERT_TRUE(staleInvalid.acknowledge);
  TEST_ASSERT_TRUE(staleInvalid.success);
  TEST_ASSERT_FALSE(staleInvalid.changed);
  TEST_ASSERT_EQUAL_UINT32(5, staleInvalid.reportedVersion);
  TEST_ASSERT_EQUAL_UINT32(5, controller.current().appliedVersion);
  TEST_ASSERT_TRUE(writes.empty());
}

void test_config_controller_rejects_invalid_newer_configs() {
  std::vector<app::RuntimeConfig> writes;
  app::ConfigController controller({}, [&](const app::RuntimeConfig& next) {
    writes.push_back(next);
    return true;
  });
  const std::vector<std::string> invalid = {
      configEnvelope(configData(4, "1999", "30000")),
      configEnvelope(configData(4, "3600001", "30000")),
      configEnvelope(configData(4, "10000", "4999")),
      configEnvelope(configData(4, "10000", "600001")),
      configEnvelope("{\"configVersion\":4,\"telemetryIntervalMs\":\"10000\",\"heartbeatIntervalMs\":30000}"),
      configEnvelope("{\"configVersion\":4,\"telemetryIntervalMs\":10000.5,\"heartbeatIntervalMs\":30000}"),
      configEnvelope("{\"configVersion\":4,\"telemetryIntervalMs\":10000}"),
      configEnvelope("{\"configVersion\":4,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000,\"extra\":1}"),
      configEnvelope(configData(4, "true", "30000")),
      "{\"schemaVersion\":\"1.0\",\"messageId\":\"cfg-msg-0001\",\"timestamp\":1797865800000,\"source\":\"esp32\",\"type\":\"config\",\"data\":{\"configVersion\":4,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000}}",
      "{\"schemaVersion\":\"2.0\",\"messageId\":\"cfg-msg-0001\",\"timestamp\":1797865800000,\"source\":\"backend\",\"type\":\"config\",\"data\":{\"configVersion\":4,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000}}",
      "{\"schemaVersion\":\"1.0\",\"messageId\":\"cfg-msg-0001\",\"timestamp\":1797865800000,\"source\":\"backend\",\"type\":\"config\",\"data\":{\"configVersion\":4,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000},\"extra\":1}",
  };

  for (const std::string& payload : invalid) {
    const app::ConfigDecision decision = controller.accept(payload);
    TEST_ASSERT_TRUE(decision.acknowledge);
    TEST_ASSERT_FALSE(decision.success);
    TEST_ASSERT_FALSE(decision.changed);
    TEST_ASSERT_EQUAL_UINT32(4, decision.reportedVersion);
    TEST_ASSERT_EQUAL_STRING("CONFIG_APPLY_FAILED", decision.errorCode.c_str());
    TEST_ASSERT_FALSE(decision.errorMessage.empty());
    TEST_ASSERT_EQUAL_UINT32(0, controller.current().appliedVersion);
    TEST_ASSERT_EQUAL_UINT32(app::kDefaultTelemetryIntervalMs,
                             controller.current().telemetryIntervalMs);
    TEST_ASSERT_EQUAL_UINT32(app::kDefaultHeartbeatIntervalMs,
                             controller.current().heartbeatIntervalMs);
  }
  TEST_ASSERT_TRUE(writes.empty());

  // An invalid candidate version still gets a correlated failure event. With
  // no applied version yet, the builder's required positive version falls
  // back to 1; the running configuration remains untouched.
  const app::ConfigDecision zeroVersion =
      controller.accept(configEnvelope(configData(0, "10000", "30000")));
  TEST_ASSERT_TRUE(zeroVersion.acknowledge);
  TEST_ASSERT_FALSE(zeroVersion.success);
  TEST_ASSERT_EQUAL_UINT32(1, zeroVersion.reportedVersion);
  TEST_ASSERT_EQUAL_UINT32(0, controller.current().appliedVersion);
}

void test_config_controller_persist_failure_keeps_old_state() {
  std::vector<app::RuntimeConfig> writes;
  bool allowPersist = false;
  app::ConfigController controller({4, 10000, 20000},
                                   [&](const app::RuntimeConfig& next) {
                                     writes.push_back(next);
                                     return allowPersist;
                                   });
  const app::ConfigDecision failed =
      controller.accept(validConfig(7, 60000, 30000));
  TEST_ASSERT_TRUE(failed.acknowledge);
  TEST_ASSERT_FALSE(failed.success);
  TEST_ASSERT_FALSE(failed.changed);
  TEST_ASSERT_EQUAL_UINT32(7, failed.reportedVersion);
  TEST_ASSERT_EQUAL_STRING("CONFIG_APPLY_FAILED", failed.errorCode.c_str());
  TEST_ASSERT_FALSE(failed.errorMessage.empty());
  TEST_ASSERT_EQUAL_UINT32(4, controller.current().appliedVersion);
  TEST_ASSERT_EQUAL_UINT32(10000, controller.current().telemetryIntervalMs);
  TEST_ASSERT_EQUAL_UINT32(20000, controller.current().heartbeatIntervalMs);

  // The failed candidate was never committed; a retry with persistence
  // available must be able to apply the same version successfully.
  allowPersist = true;
  const app::ConfigDecision retried =
      controller.accept(validConfig(7, 60000, 30000));
  TEST_ASSERT_TRUE(retried.success);
  TEST_ASSERT_TRUE(retried.changed);
  TEST_ASSERT_EQUAL_UINT32(7, controller.current().appliedVersion);
  TEST_ASSERT_EQUAL_UINT32(60000, controller.current().telemetryIntervalMs);
  TEST_ASSERT_EQUAL_UINT32(30000, controller.current().heartbeatIntervalMs);
  TEST_ASSERT_EQUAL_UINT(2, static_cast<unsigned>(writes.size()));
}

void test_config_controller_ignores_uncorrelatable_messages() {
  int calls = 0;
  app::ConfigController controller({3, 10000, 30000},
                                   [&](const app::RuntimeConfig&) {
                                     ++calls;
                                     return true;
                                   });
  const std::vector<std::string> ignored = {
      "not-json",
      "",
      "[]",
      "{\"schemaVersion\":\"1.0\",\"source\":\"backend\",\"type\":\"config\",\"data\":{\"configVersion\":9,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000}}",
      "{\"schemaVersion\":\"1.0\",\"messageId\":\"short\",\"source\":\"backend\",\"type\":\"config\",\"data\":{\"configVersion\":9,\"telemetryIntervalMs\":10000,\"heartbeatIntervalMs\":30000}}",
      replaceFirst(validConfig(9, 10000, 30000), "\"messageId\":\"cfg-msg-0001\",", ""),
  };
  for (const std::string& payload : ignored) {
    const app::ConfigDecision decision = controller.accept(payload);
    TEST_ASSERT_FALSE(decision.acknowledge);
    TEST_ASSERT_FALSE(decision.success);
    TEST_ASSERT_FALSE(decision.changed);
    TEST_ASSERT_EQUAL_UINT32(3, controller.current().appliedVersion);
  }
  TEST_ASSERT_EQUAL_INT(0, calls);

  // A structurally valid but over-long payload is dropped before parsing.
  const std::string oversized = validConfig(9, 10000, 30000) + std::string(4200, ' ');
  TEST_ASSERT_FALSE(controller.accept(oversized).acknowledge);
  TEST_ASSERT_EQUAL_INT(0, calls);
}

}  // namespace

void setUp() {}
void tearDown() {}

int main(int /*argc*/, char** /*argv*/) {
  UNITY_BEGIN();
  RUN_TEST(test_metric_ranges_and_invalid_readings);
  RUN_TEST(test_telemetry_payload_shape_and_units);
  RUN_TEST(test_sensor_fault_event_and_diagnostic_sanitizing);
  RUN_TEST(test_config_applied_payload_shapes_success_and_failure);
  RUN_TEST(test_telemetry_topic_and_retention);
  RUN_TEST(test_aht20_crc_status_and_conversion);
  RUN_TEST(test_bmp280_calibration_and_pressure_compensation);
  RUN_TEST(test_bh1750_conversion);
  RUN_TEST(test_telemetry_scheduler_is_wrap_safe_and_has_no_catch_up);
  RUN_TEST(test_sensor_fault_limiter_is_per_metric_and_rate_limited);
  RUN_TEST(test_config_controller_applies_newer_version_and_persists);
  RUN_TEST(test_config_controller_duplicate_and_lower_versions_are_noops);
  RUN_TEST(test_config_controller_rejects_invalid_newer_configs);
  RUN_TEST(test_config_controller_persist_failure_keeps_old_state);
  RUN_TEST(test_config_controller_ignores_uncorrelatable_messages);
  return UNITY_END();
}
