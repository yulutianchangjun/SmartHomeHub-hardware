#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app/AppConfig.h"
#include "app/CommandHandler.hpp"
#include "app/FanControl.h"
#include "app/MqttTransport.h"
#include "app/Protocol.hpp"
#include "app/WifiTime.h"

namespace app {

// Top-level orchestrator. It wires the Wi-Fi/SNTP clock, MQTT transport, the
// host-tested protocol core and the fan output together; setup() and loop()
// only delegate to this single object.
class App {
 public:
  static App& instance();

  void begin();
  void loop();

 private:
  App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  bool publishMessage(PublishChannel channel, const std::string& payload);
  bool publishBatch(const std::vector<OutgoingMessage>& messages);
  bool subscribeRequiredTopics();
  bool beginOnlineSession();
  bool startMqttAttempt();
  bool processInbound(const MqttTransport::Inbound& inbound);
  bool drainInboundQueue();
  bool serviceHeartbeatIfDue(uint32_t tick);
  void scheduleReconnect();
  void failTransport(const char* where);
  void runOnlineLoop(uint32_t tick);
  std::string makeUuidV4();
  std::string nextMessageId();

  const AppConfig& config_;
  FanControl fan_;
  WifiTime wifiTime_;
  MqttTransport mqtt_;

  std::unique_ptr<Topics> topics_;
  std::unique_ptr<CommandHandler> handler_;
  DeviceState state_;
  std::string clientId_;
  std::string topicCommand_;
  std::string topicConfig_;
  std::string topicAutomation_;
  std::string topicAvailability_;
  std::string willTopic_;
  std::string willPayload_;
  std::string bootId_;

  bool online_ = false;
  bool onlineAnnounced_ = false;
  bool bootEventSent_ = false;
  uint32_t backoffMs_ = 0;
  uint32_t nextMqttAttemptMs_ = 0;
  uint32_t lastHeartbeatMs_ = 0;
};

}  // namespace app
