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
#include "app/Esp32Buttons.h"
#include "app/Esp32OledDisplay.h"
#include "app/FanControl.h"
#include "app/IClock.h"
#include "app/IMqttTransport.h"
#include "app/INvsStore.h"
#include "app/IWifiLink.h"
#include "app/IWifiProvisioning.h"
#include "app/LocalControl.hpp"
#include "app/ProvisioningConfig.hpp"
#include "app/ProvisioningSession.hpp"
#include "app/ProvisioningStore.hpp"
#include "app/Protocol.hpp"
#include "app/ReconnectScheduler.hpp"
#include "app/SensorHub.h"
#include "app/Telemetry.hpp"
#include "app/TelemetryRuntime.hpp"
#include "app/Ws2812AmbientLight.h"

namespace app {

// Top-level orchestrator. It depends only on the network/clock/storage ports
// (IClock, INvsStore, IWifiLink, IMqttTransport, IWifiProvisioning); the ESP32
// adapters and host fakes implement those interfaces. Normal connectivity is
// Wi-Fi STA + SNTP + MQTT 5.0 to an EMQX broker; the firmware never calls the
// backend HTTP API. With no valid provisioning record it enters a non-blocking
// local SoftAP portal instead of halting.
class App {
 public:
  static App& instance();

  void begin();
  void loop();

 private:
  App(IClock& clock, INvsStore& nvsStore, IWifiProvisioning& provisioningPortal);
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  bool publishMessage(PublishChannel channel, const std::string& payload);
  bool publishBatch(const std::vector<OutgoingMessage>& messages);
  bool subscribeRequiredTopics();
  bool beginOnlineSession();
  bool startMqttAttempt();
  bool processInbound(const IMqttTransport::Inbound& inbound);
  bool handleConfigMessage(const std::string& payload);
  bool handleAutomationMessage(const std::string& payload);
  bool publishAutomationOutcomes(
      const std::vector<AutomationOutcome>& outcomes);
  bool drainInboundQueue();
  bool serviceHeartbeatIfDue(uint32_t tick);
  bool serviceTelemetry(uint32_t tick);
  bool serviceLocalPanel(uint32_t tick);
  void scheduleReconnect();
  void failTransport(const char* where);
  void runOnlineLoop(uint32_t tick);
  std::string makeUuidV4();
  std::string nextMessageId();
  void applyNetworkConfig(ProvisioningConfig network, const char* source);
  void enterProvisioningMode();
  void startProvisioningPortal();
  void serviceProvisioningLoop();
  void serviceConsole();
  void handleConsoleCommand(const std::string& command);
  void printStatus();

  IClock& clock_;
  INvsStore& nvsStore_;
  IWifiProvisioning& provisioningPortal_;
  ProvisioningConfig activeNetwork_{};
  AppConfig config_;
  FanControl fan_;
  Ws2812AmbientLight ambientLight_;
  std::unique_ptr<IWifiLink> wifiLink_;
  std::unique_ptr<IMqttTransport> mqtt_;
  ProvisioningStore provisioningStore_;
  ProvisioningSession provisioningSession_;
  ReconnectScheduler reconnect_;
  ConfigStore configStore_;
  AutomationStore automationStore_;
  SensorHub sensors_;
  Esp32Buttons buttons_;
  Esp32OledDisplay oled_;
  LocalPanel localPanel_;
  SensorSnapshot lastSensorSnapshot_{};
  uint32_t lastPanelDisplayMs_ = 0;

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
  uint32_t lastHeartbeatMs_ = 0;
  bool telemetryInFlight_ = false;
  bool provisioningMode_ = false;
  uint32_t provisioningRetryAtMs_ = 0;
  std::string provisioningApName_;
  std::string consoleLine_;
  bool consoleLineOverflow_ = false;
};

}  // namespace app
