#include "app/ConfigStore.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace app {
namespace {

constexpr const char* kNamespace = "smartenv";
constexpr const char* kRecordKey = "runtime_cfg";
constexpr std::uint32_t kRecordMagic = 0x53454333U;
constexpr std::uint16_t kRecordLayout = 1;

struct StoredConfig {
  std::uint32_t magic;
  std::uint16_t layoutVersion;
  std::uint16_t reserved;
  std::uint32_t appliedVersion;
  std::uint32_t telemetryIntervalMs;
  std::uint32_t heartbeatIntervalMs;
  std::uint32_t crc32;
};

static_assert(sizeof(StoredConfig) == 24,
              "StoredConfig must have a stable, packed NVS layout");

std::uint32_t crc32Ieee(const std::uint8_t* data, std::size_t length) {
  std::uint32_t crc = 0xFFFFFFFFUL;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
    }
  }
  return crc ^ 0xFFFFFFFFUL;
}

std::uint32_t recordCrc(const StoredConfig& record) {
  return crc32Ieee(reinterpret_cast<const std::uint8_t*>(&record),
                   offsetof(StoredConfig, crc32));
}

bool validStored(const StoredConfig& record) {
  if (record.magic != kRecordMagic ||
      record.layoutVersion != kRecordLayout || record.reserved != 0 ||
      record.crc32 != recordCrc(record)) {
    return false;
  }
  RuntimeConfig runtime{};
  runtime.appliedVersion = record.appliedVersion;
  runtime.telemetryIntervalMs = record.telemetryIntervalMs;
  runtime.heartbeatIntervalMs = record.heartbeatIntervalMs;
  return runtime.appliedVersion >= 1 && isRuntimeConfigValid(runtime);
}

}  // namespace

bool ConfigStore::load(RuntimeConfig& out) const {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) {
    return false;
  }
  if (prefs.getBytesLength(kRecordKey) != sizeof(StoredConfig)) {
    prefs.end();
    return false;
  }
  StoredConfig record{};
  if (prefs.getBytes(kRecordKey, &record, sizeof(record)) !=
      sizeof(record)) {
    prefs.end();
    return false;
  }
  prefs.end();
  if (!validStored(record)) {
    Serial.println("[config] NVS record missing or invalid; using defaults");
    return false;
  }
  RuntimeConfig restored{};
  restored.appliedVersion = record.appliedVersion;
  restored.telemetryIntervalMs = record.telemetryIntervalMs;
  restored.heartbeatIntervalMs = record.heartbeatIntervalMs;
  out = restored;
  return true;
}

bool ConfigStore::save(const RuntimeConfig& config) const {
  if (config.appliedVersion < 1 || !isRuntimeConfigValid(config)) {
    return false;
  }
  StoredConfig record{};
  record.magic = kRecordMagic;
  record.layoutVersion = kRecordLayout;
  record.reserved = 0;
  record.appliedVersion = config.appliedVersion;
  record.telemetryIntervalMs = config.telemetryIntervalMs;
  record.heartbeatIntervalMs = config.heartbeatIntervalMs;
  record.crc32 = recordCrc(record);

  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    return false;
  }
  const bool written =
      prefs.putBytes(kRecordKey, &record, sizeof(record)) == sizeof(record);
  StoredConfig verification{};
  const bool readBack =
      prefs.getBytes(kRecordKey, &verification, sizeof(verification)) ==
          sizeof(verification) &&
      std::memcmp(&verification, &record, sizeof(record)) == 0 &&
      validStored(verification);
  prefs.end();
  return written && readBack;
}

}  // namespace app
