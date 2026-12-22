#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app/AppConfig.h"
#include "app/Automation.hpp"
#include "app/AutomationStore.h"
#include "app/CommandHandler.hpp"
#include "app/ConfigController.hpp"
#include "app/ConfigStore.h"
#include "app/FanControl.h"
#include "app/MqttTransport.h"
#include "app/Protocol.hpp"
#include "app/SensorHub.h"
#include "app/Telemetry.hpp"
#include "app/TelemetryRuntime.hpp"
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
  bool handleConfigMessage(const std::string& payload);
  bool handleAutomationMessage(const std::string& payload);
  bool publishAutomationOutcomes(
      const std::vector<AutomationOutcome>& outcomes);
  bool drainInboundQueue();
  bool serviceHeartbeatIfDue(uint32_t tick);
  bool serviceTelemetry(uint32_t tick);
  void scheduleReconnect();
  void failTransport(const char* where);
  void runOnlineLoop(uint32_t tick);
  std::string makeUuidV4();
  std::string nextMessageId();

  const AppConfig& config_;
  FanControl fan_;
  WifiTime wifiTime_;
  MqttTransport mqtt_;
  ConfigStore configStore_;
  AutomationStore automationStore_;
  SensorHub sensors_;

  std::unique_ptr<Topics> topics_;
  std::unique_ptr<CommandHandler> handler_;
  std::unique_ptr<ConfigController> configController_;
  std::unique_ptr<AutomationController> automationController_;
  std::unique_ptr<DeviceActionExecutor> automationExecutor_;
  std::unique_ptr<TelemetryScheduler> telemetryScheduler_;
  SensorFaultLimiter sensorFaultLimiter_;
  RuntimeConfig runtimeConfig_{};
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
  bool telemetryInFlight_ = false;
};

}  // namespace app
