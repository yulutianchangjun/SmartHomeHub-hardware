#pragma once

#include <string>
#include <vector>

namespace app {

// Port for the MQTT 5 transport to the configured EMQX broker (never an HTTP
// call to the Spring backend). App keeps all protocol handling and only sees
// complete publications and transport outcomes.
class IMqttTransport {
 public:
  struct Inbound {
    std::string topic;
    std::string payload;
  };

  enum class PollResult {
    kTimeout,
    kMessage,
    kError,
  };

  virtual ~IMqttTransport() = default;

  virtual bool connect(const std::string& clientId,
                       const std::string& willTopic,
                       const std::string& willPayload) = 0;
  virtual void close(bool graceful) = 0;
  virtual bool isInitialized() const = 0;
  virtual bool isConnected() const = 0;
  virtual bool publish(const std::string& topic, const std::string& payload,
                       bool retain) = 0;
  virtual bool subscribe(const std::vector<std::string>& filters) = 0;
  virtual PollResult poll(int timeoutMs) = 0;
  virtual bool popInbound(Inbound& out) = 0;
};

}  // namespace app
