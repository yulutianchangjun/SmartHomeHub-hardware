#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace app {

inline constexpr const char* kSchemaVersion = "1.0";
inline constexpr int64_t kMinEpochMs = 946684800000LL;  // 2000-01-01T00:00:00Z
inline constexpr std::size_t kMaxPayloadBytes = 4096;
inline constexpr std::uint32_t kHeartbeatIntervalMs = 30000;

// The complete safe default state from DEVICE_STATE.md §3. Only fanPower is
// ever changed by this firmware; the remaining fields document the protocol
// defaults and are reported truthfully as not actively driven by this build.
struct DeviceState {
  bool fanPower = false;
  bool ambientPower = false;
  int ambientBrightness = 100;
  int ambientRed = 255;
  int ambientGreen = 255;
  int ambientBlue = 255;
  bool buzzerPower = false;
  bool displayPower = true;
  std::string mode = "automatic";
};

enum class PublishChannel {
  CommandAck,
  CommandResult,
  State,
  Availability,
  Event,
  Telemetry,
};

struct OutgoingMessage {
  PublishChannel channel;
  std::string payload;
};

class Topics {
 public:
  explicit Topics(std::string deviceId);
  const std::string& deviceId() const { return deviceId_; }
  std::string prefix() const;
  std::string command() const;
  std::string commandAck() const;
  std::string commandResult() const;
  std::string state() const;
  std::string event() const;
  std::string availability() const;
  std::string config() const;
  std::string automation() const;
  std::string telemetryEnvironment() const;
  std::string clientId() const;
  std::string topicFor(PublishChannel channel) const;

 private:
  std::string deviceId_;
};

bool isValidDeviceId(const std::string& deviceId);
bool isProtocolId(const std::string& value);
bool isRetainedChannel(PublishChannel channel);

// Formats exactly 16 random bytes as a lowercase UUID v4 string.
std::string formatUuidV4(const std::uint8_t bytes[16]);

// All builders emit compact UTF-8 JSON matching schemaVersion 1.0 envelopes.
std::string buildAvailabilityJson(const std::string& messageId,
                                  int64_t timestampMs,
                                  bool online,
                                  const std::string& reason);
std::string buildStateJson(const std::string& messageId,
                           int64_t timestampMs,
                           const DeviceState& state);
std::string buildCommandAckAcceptedJson(const std::string& messageId,
                                        const std::string& commandId,
                                        int64_t timestampMs);
std::string buildCommandAckRejectedJson(const std::string& messageId,
                                        const std::string& commandId,
                                        int64_t timestampMs,
                                        const std::string& code,
                                        const std::string& reason);
std::string buildCommandResultSuccessJson(const std::string& messageId,
                                          const std::string& commandId,
                                          int64_t timestampMs,
                                          bool fanPower);
std::string buildCommandResultFailureJson(const std::string& messageId,
                                          const std::string& commandId,
                                          int64_t timestampMs,
                                          const std::string& code,
                                          const std::string& message);
std::string buildHeartbeatJson(const std::string& messageId,
                               int64_t timestampMs,
                               std::uint64_t uptimeMs);
std::string buildDeviceBootJson(const std::string& messageId,
                                int64_t timestampMs,
                                const std::string& bootId,
                                const std::string& firmwareVersion);

}  // namespace app
