#include "app/AutomationStore.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace app {
namespace {

constexpr const char* kNamespace = "smartenv";
constexpr const char* kRecordKey = "automation_cfg";
constexpr std::uint32_t kRecordMagic = 0x53454134U;
constexpr std::uint16_t kRecordLayout = 1;

struct StoredAutomation {
  std::uint32_t magic;
  std::uint16_t layoutVersion;
  std::uint16_t reserved;
  std::int64_t automationVersion;
  std::uint32_t payloadLength;
  std::uint32_t payloadCrc32;
  std::uint32_t headerCrc32;
  std::uint8_t payload[kMaxPayloadBytes];
};

static_assert(offsetof(StoredAutomation, headerCrc32) == 24,
              "StoredAutomation header layout must stay stable");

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

bool validRecord(const StoredAutomation& record) {
  if (record.magic != kRecordMagic ||
      record.layoutVersion != kRecordLayout || record.reserved != 0 ||
      record.payloadLength < 1 || record.payloadLength > kMaxPayloadBytes) {
    return false;
  }
  const std::uint32_t headerCrc =
      crc32Ieee(reinterpret_cast<const std::uint8_t*>(&record),
                offsetof(StoredAutomation, headerCrc32));
  if (record.headerCrc32 != headerCrc) {
    return false;
  }
  return record.payloadCrc32 ==
         crc32Ieee(record.payload, record.payloadLength);
}

}  // namespace

bool AutomationStore::load(AutomationSnapshot& out,
                           const AutomationCapabilities& capabilities) const {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) {
    return false;
  }
  if (prefs.getBytesLength(kRecordKey) != sizeof(StoredAutomation)) {
    prefs.end();
    return false;
  }
  StoredAutomation record{};
  const bool read = prefs.getBytes(kRecordKey, &record, sizeof(record)) ==
                    sizeof(record);
  prefs.end();
  if (!read || !validRecord(record)) {
    return false;
  }

  const std::string payload(
      reinterpret_cast<const char*>(record.payload), record.payloadLength);
  AutomationSnapshot parsed;
  std::string error;
  if (!parseAutomationPayload(payload, capabilities, parsed, error)) {
    return false;
  }
  if (parsed.automationVersion < 1 ||
      parsed.automationVersion != record.automationVersion) {
    return false;
  }
  out = std::move(parsed);
  return true;
}

bool AutomationStore::save(const AutomationSnapshot& snapshot,
                           const std::string& payload) const {
  if (snapshot.automationVersion < 1 || payload.empty() ||
      payload.size() > kMaxPayloadBytes) {
    return false;
  }
  StoredAutomation record{};
  record.magic = kRecordMagic;
  record.layoutVersion = kRecordLayout;
  record.reserved = 0;
  record.automationVersion = snapshot.automationVersion;
  record.payloadLength = static_cast<std::uint32_t>(payload.size());
  std::memcpy(record.payload, payload.data(), payload.size());
  record.payloadCrc32 = crc32Ieee(record.payload, record.payloadLength);
  record.headerCrc32 =
      crc32Ieee(reinterpret_cast<const std::uint8_t*>(&record),
                offsetof(StoredAutomation, headerCrc32));

  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    return false;
  }
  const bool written =
      prefs.putBytes(kRecordKey, &record, sizeof(record)) == sizeof(record);
  StoredAutomation verification{};
  const bool readBack =
      prefs.getBytes(kRecordKey, &verification, sizeof(verification)) ==
          sizeof(verification) &&
      std::memcmp(&verification, &record, sizeof(record)) == 0 &&
      validRecord(verification);
  prefs.end();
  return written && readBack;
}

}  // namespace app
