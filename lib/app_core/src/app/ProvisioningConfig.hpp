#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace app {

// ---- Limits shared by the portal form and the NVS record -------------------
inline constexpr std::size_t kProvisioningWifiSsidMax = 32;
inline constexpr std::size_t kProvisioningWifiPasswordMax = 64;
inline constexpr std::size_t kProvisioningBrokerHostMax = 253;
inline constexpr std::size_t kProvisioningBrokerUserMax = 128;
inline constexpr std::size_t kProvisioningBrokerPasswordMax = 128;
inline constexpr std::size_t kProvisioningDeviceIdMax = 32;
inline constexpr std::size_t kProvisioningSntpServerMax = 253;
inline constexpr std::size_t kProvisioningFormMaxBytes = 4096;

inline constexpr char kDefaultProvisioningSntpServer[] = "pool.ntp.org";

// Network settings owned by the local provisioning flow. They describe the
// Wi-Fi station, the EMQX MQTT broker (hostname, never a Spring/HTTP URL), the
// device identity and the SNTP server. Credentials are deliberately plain
// strings here; they must never be printed or embedded in HTML.
struct ProvisioningConfig {
  std::string wifiSsid;
  std::string wifiPassword;  // empty = open network; otherwise 8..63 ASCII or 64 hex
  std::string brokerHost;    // bare hostname or IPv4 of the EMQX MQTT listener
  std::uint16_t brokerPort = 1883;
  std::string brokerUsername;  // empty = anonymous broker (development only)
  std::string brokerPassword;
  std::string deviceId;
  std::string sntpServer = kDefaultProvisioningSntpServer;
};

// Validates every field. Error strings name a field and rule, never a value,
// so they are safe to show in the portal and write to logs.
bool validateProvisioningConfig(const ProvisioningConfig& config,
                                std::string& error);

// Parses an application/x-www-form-urlencoded body with these exact keys:
//   wifiSsid, wifiPassword, brokerHost, brokerPort, brokerUsername,
//   brokerPassword, deviceId, sntpServer
// Required: wifiSsid, brokerHost, brokerPort, deviceId. Unknown, duplicate,
// empty (e.g. trailing &) or malformed fields are rejected, as is a body over
// kProvisioningFormMaxBytes. `out` is only replaced after full validation.
bool parseProvisioningForm(const std::string& body, ProvisioningConfig& out,
                           std::string& error);

// ---- Versioned NVS record --------------------------------------------------
// Fixed 36-byte little-endian header followed by the seven UTF-8/byte fields
// in this order: wifiSsid, wifiPassword, brokerHost, brokerUsername,
// brokerPassword, deviceId, sntpServer. The header carries its own CRC32 and a
// payload CRC32; deserialization also re-runs full field validation and rejects
// trailing/truncated data.
inline constexpr std::size_t kProvisioningRecordHeaderBytes = 36;
inline constexpr std::uint32_t kProvisioningRecordMagic = 0x53455037UL;
inline constexpr std::uint16_t kProvisioningRecordLayout = 1;
inline constexpr std::size_t kProvisioningRecordMaxBytes =
    kProvisioningRecordHeaderBytes + kProvisioningWifiSsidMax +
    kProvisioningWifiPasswordMax + kProvisioningBrokerHostMax +
    kProvisioningBrokerUserMax + kProvisioningBrokerPasswordMax +
    kProvisioningDeviceIdMax + kProvisioningSntpServerMax;

bool serializeProvisioningRecord(const ProvisioningConfig& config,
                                 std::vector<std::uint8_t>& out,
                                 std::string& error);
bool deserializeProvisioningRecord(const std::uint8_t* data,
                                   std::size_t length,
                                   ProvisioningConfig& out, std::string& error);
bool deserializeProvisioningRecord(const std::vector<std::uint8_t>& data,
                                   ProvisioningConfig& out, std::string& error);

}  // namespace app
