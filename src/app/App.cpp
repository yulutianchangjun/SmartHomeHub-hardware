#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>

#include "app/App.h"
#include "app/Esp32Clock.h"
#include "app/Esp32NvsStore.h"
#include "app/Esp32WifiProvisioning.h"
#include "app/MqttTransport.h"
#include "app/WifiTime.h"

#ifndef WOLFMQTT_V5
#error "This firmware requires wolfMQTT with WOLFMQTT_V5 enabled (MQTT 5.0)."
#endif

#include <wolfmqtt/version.h>

#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>

namespace app {
namespace {

constexpr std::size_t kMaxInboundPerLoop = 4;
constexpr std::size_t kConsoleLineMaxBytes = 96;

std::string textOrEmpty(const char* value) {
  return value == nullptr ? std::string() : std::string(value);
}

// Build-time defaults are only a seed for installs that do not use the local
// portal. They are validated with the same rules as a portal submission.
ProvisioningConfig compiledProvisioningConfig() {
  ProvisioningConfig config;
  config.wifiSsid = textOrEmpty(kAppConfig.wifi.ssid);
  config.wifiPassword = textOrEmpty(kAppConfig.wifi.password);
  config.brokerHost = textOrEmpty(kAppConfig.emqxBroker.host);
  config.brokerPort = kAppConfig.emqxBroker.port;
  config.brokerUsername = textOrEmpty(kAppConfig.emqxBroker.username);
  config.brokerPassword = textOrEmpty(kAppConfig.emqxBroker.password);
  config.deviceId = textOrEmpty(kAppConfig.device.id);
  config.sntpServer = textOrEmpty(kAppConfig.wifi.sntpServer);
  return config;
}

std::string makeSetupApName() {
  const uint64_t mac = ESP.getEfuseMac();
  char suffix[8] = {};
  std::snprintf(suffix, sizeof(suffix), "%06llX",
                static_cast<unsigned long long>(mac & 0xFFFFFFULL));
  return std::string("SmartHomeHub-Setup-") + suffix;
}

std::string normalizeConsoleCommand(const std::string& line) {
  std::size_t begin = 0;
  std::size_t end = line.size();
  while (begin < end && (line[begin] == ' ' || line[begin] == '\t')) {
    ++begin;
  }
  while (end > begin &&
         (line[end - 1] == ' ' || line[end - 1] == '\t')) {
    --end;
  }
  std::string command;
  command.reserve(end - begin);
  for (std::size_t i = begin; i < end; ++i) {
    const char c = line[i];
    command.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a')
                                             : c);
  }
  return command;
}

std::string inboundMessageId(const std::string& payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) {
    return {};
  }
  const JsonVariant value = doc["messageId"];
  if (!value.is<const char*>()) {
    return {};
  }
  const char* id = value.as<const char*>();
  return id != nullptr ? std::string(id) : std::string();
}

bool deviceStateChanged(const DeviceState& before, const DeviceState& after) {
  return before.fanPower != after.fanPower ||
         before.ambientPower != after.ambientPower ||
         before.ambientBrightness != after.ambientBrightness ||
         before.ambientRed != after.ambientRed ||
         before.ambientGreen != after.ambientGreen ||
         before.ambientBlue != after.ambientBlue ||
         before.buzzerPower != after.buzzerPower ||
         before.displayPower != after.displayPower || before.mode != after.mode;
}

}  // namespace

App& App::instance() {
  static Esp32Clock clock;
  static Esp32NvsStore nvsStore;
  static Esp32WifiProvisioning provisioningPortal;
  static App instance(clock, nvsStore, provisioningPortal);
  return instance;
}

App::App(IClock& clock, INvsStore& nvsStore,
         IWifiProvisioning& provisioningPortal)
    : clock_(clock),
      nvsStore_(nvsStore),
      provisioningPortal_(provisioningPortal),
      config_(kAppConfig),
      fan_(config_.hardware.fanGpio, config_.hardware.buzzerGpio),
      ambientLight_(config_.panel.ws2812Gpio),
      provisioningStore_(nvsStore_),
      provisioningSession_(provisioningPortal_, provisioningStore_, clock_),
      reconnect_(config_.mqttTuning.reconnectInitialMs,
                 config_.mqttTuning.reconnectMaxMs) {}

std::string App::makeUuidV4() {
  uint8_t bytes[16];
  clock_.fillRandomBytes(bytes, sizeof(bytes));
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
  return formatUuidV4(bytes);
}

// Every outbound application message gets a fresh UUID-based messageId. This
// includes every CONNECT's LWT payload and every publish retry built by the
// command handler; two messages never intentionally share the same id.
std::string App::nextMessageId() { return "esp32-" + makeUuidV4(); }

void App::begin() {
  Serial.begin(115200);
  delay(150);
  Serial.println();
  Serial.printf("SmartHomeHub Phase 4 firmware %s (local provisioning)\n",
                kAppConfig.device.firmwareVersion);
  Serial.println(
      "[topology] MQTT 5.0 client -> EMQX MQTT broker only; the Spring "
      "backend HTTP API is never called");

  fan_.begin();
  buttons_.begin(config_.panel);
  ambientLight_.begin();
  ambientLight_.apply(state_);

  // The OLED, the ambient light and the three buttons must work whether or
  // not Wi-Fi, SNTP or EMQX is available. Start them before the provisioning
  // branch so a board without a network record still shows sensor data.
  sensors_.begin(config_.sensors);
  oled_.begin(config_.sensors);

  // Defaults come from compiled configuration; a persisted record replaces
  // them only after its magic, layout, CRC and ranges all validate.
  runtimeConfig_ = RuntimeConfig{};
  runtimeConfig_.heartbeatIntervalMs = config_.device.heartbeatIntervalMs;
  const bool restored = configStore_.load(runtimeConfig_);
  configController_.reset(new ConfigController(
      runtimeConfig_, [this](const RuntimeConfig& next) {
        return configStore_.save(next);
      }));
  telemetryScheduler_.reset(
      new TelemetryScheduler(runtimeConfig_.telemetryIntervalMs,
                             clock_.millis()));
  Serial.printf(
      "[config] runtime appliedVersion=%lu telemetryIntervalMs=%lu "
      "heartbeatIntervalMs=%lu (%s)\n",
      static_cast<unsigned long>(runtimeConfig_.appliedVersion),
      static_cast<unsigned long>(runtimeConfig_.telemetryIntervalMs),
      static_cast<unsigned long>(runtimeConfig_.heartbeatIntervalMs),
      restored ? "NVS" : "defaults");

  AutomationSnapshot restoredAutomation;
  const bool automationRestored = automationStore_.load(
      restoredAutomation, kFanOnlyAutomationCapabilities);
  if (!automationRestored) {
    restoredAutomation = AutomationSnapshot{};
  }
  automationExecutor_.reset(new DeviceActionExecutor(
      state_, [this](bool power) { return fan_.setPower(power); }));
  automationController_.reset(new AutomationController(
      restoredAutomation, kFanOnlyAutomationCapabilities,
      [this](const AutomationSnapshot& snapshot, const std::string& payload) {
        return automationStore_.save(snapshot, payload);
      }));
  Serial.printf(
      "[automation] local engine ready: automationVersion=%lld rules=%u "
      "capabilities=fan.setPower (%s)\n",
      static_cast<long long>(restoredAutomation.automationVersion),
      static_cast<unsigned>(restoredAutomation.rules.size()),
      automationRestored ? "NVS" : "defaults");

  // Runtime provisioning in NVS wins over build-time defaults. A corrupt or
  // absent NVS record falls back to compiled defaults only if those validate.
  StartupNetworkSelection selection =
      resolveStartupNetwork(provisioningStore_, compiledProvisioningConfig());
  if (!selection.usable()) {
    Serial.printf(
        "[config] no usable network configuration in NVS or compiled "
        "defaults: %s\n",
        selection.error.c_str());
    Serial.println(
        "[provision] entering non-blocking local setup portal; fan/buzzer "
        "remain LOW");
    enterProvisioningMode();
    return;
  }
  const char* source = "NVS";
  if (selection.source == StartupConfigSource::kCompiledDefaults) {
    Serial.println(
        "[config] no valid network provisioning record in NVS; trying "
        "build-time defaults");
    source = "compiled defaults";
  }
  applyNetworkConfig(std::move(selection.config), source);

  topics_.reset(new Topics(config_.device.id));
  clientId_ = topics_->clientId();
  topicCommand_ = topics_->command();
  topicConfig_ = topics_->config();
  topicAutomation_ = topics_->automation();
  topicAvailability_ = topics_->availability();
  bootId_ = makeUuidV4();
  handler_.reset(new CommandHandler(
      state_, [this]() { return nextMessageId(); }));
  Serial.printf("[boot] deviceId=%s clientId=%s bootId=%s\n",
                config_.device.id, clientId_.c_str(), bootId_.c_str());
  Serial.printf("[topics] subscribe: %s ; %s ; %s\n", topicCommand_.c_str(),
                topicConfig_.c_str(), topicAutomation_.c_str());
  Serial.printf(
      "[mqtt] EMQX broker=%s:%u MQTT 5.0 via wolfMQTT %s (WOLFMQTT_V5, "
      "plaintext TCP only)\n",
                config_.emqxBroker.host,
                static_cast<unsigned>(config_.emqxBroker.port),
                LIBWOLFMQTT_VERSION_STRING);

  wifiLink_.reset(
      new WifiTime(config_.wifi, config_.mqttTuning.wifiKickIntervalMs));
  mqtt_.reset(new MqttTransport(config_.emqxBroker, config_.mqttTuning));
  const uint32_t now = clock_.millis();
  wifiLink_->begin(now);
  reconnect_.reset(now);
  Serial.println(
      "[console] serial commands at 115200 baud: help, status, provision, "
      "clear, reboot");
}

void App::loop() {
  serviceConsole();
  const uint32_t tick = clock_.millis();
  if (!serviceLocalPanel(tick)) {
    failTransport("local panel state publish");
    return;
  }
  if (provisioningMode_) {
    serviceProvisioningLoop();
    (void)serviceTelemetry(clock_.millis());
    return;
  }

  const WifiLinkEvents net = wifiLink_->poll(tick);

  if (!net.connected) {
    if (online_ || mqtt_->isInitialized()) {
      Serial.println("[wifi] link lost; closing MQTT session");
      mqtt_->close(false);
      telemetryInFlight_ = false;
      sensors_.cancelSample();
    }
    online_ = false;
    if (net.linkLost) {
      reconnect_.onLinkLost();
    }
    // DEVICE automation is local: sampling and rule evaluation continue
    // without Wi-Fi/MQTT. Online-only publishing is skipped by serviceTelemetry.
    serviceTelemetry(tick);
    delay(5);
    return;
  }

  if (net.linkUp) {
    reconnect_.onLinkUp(tick);
  }
  if (!net.timeSynced) {
    serviceTelemetry(tick);
    delay(5);
    return;
  }

  if (online_) {
    runOnlineLoop(tick);
    delay(5);
    return;
  }

  if (reconnect_.due(tick)) {
    Serial.println("[mqtt] attempting EMQX broker connection...");
    if (startMqttAttempt()) {
      wifiLink_->noteHealthy(clock_.millis());
    } else {
      mqtt_->close(false);
      scheduleReconnect();
    }
  }

  serviceTelemetry(clock_.millis());
  delay(5);
}

bool App::publishMessage(PublishChannel channel, const std::string& payload) {
  if (!mqtt_ || !mqtt_->isConnected()) {
    Serial.println("[mqtt] publish skipped: not connected");
    return false;
  }
  const std::string topic = topics_->topicFor(channel);
  return mqtt_->publish(topic, payload, isRetainedChannel(channel));
}

bool App::publishBatch(const std::vector<OutgoingMessage>& messages) {
  for (const OutgoingMessage& message : messages) {
    if (!publishMessage(message.channel, message.payload)) {
      return false;
    }
  }
  return true;
}

bool App::subscribeRequiredTopics() {
  const std::vector<std::string> filters{topicCommand_, topicConfig_,
                                         topicAutomation_};
  return mqtt_->subscribe(filters);
}

bool App::beginOnlineSession() {
  if (!subscribeRequiredTopics()) {
    return false;
  }

  const int64_t timestamp = clock_.epochMs();
  const char* reason = onlineAnnounced_ ? "reconnect" : "boot";
  const std::string availability =
      buildAvailabilityJson(nextMessageId(), timestamp, true, reason);
  if (!publishMessage(PublishChannel::Availability, availability)) {
    return false;
  }
  onlineAnnounced_ = true;

  const std::string state = buildStateJson(nextMessageId(), timestamp, state_);
  if (!publishMessage(PublishChannel::State, state)) {
    return false;
  }

  if (!bootEventSent_) {
    const std::string boot = buildDeviceBootJson(
        nextMessageId(), timestamp, bootId_,
        std::string(config_.device.firmwareVersion));
    if (!publishMessage(PublishChannel::Event, boot)) {
      return false;
    }
    bootEventSent_ = true;
  }

  lastHeartbeatMs_ = clock_.millis();
  if (telemetryScheduler_) {
    telemetryScheduler_->reset(lastHeartbeatMs_);
  }
  telemetryInFlight_ = false;
  sensors_.cancelSample();
  reconnect_.onSessionEstablished();
  Serial.printf(
      "[online] availability=online reason=%s, subscriptions active, retained "
      "state sent\n",
      reason);
  return true;
}

// Establish a brand-new network + MQTT session. The will payload, including
// its messageId, is built here and never reused by another CONNECT.
bool App::startMqttAttempt() {
  willTopic_ = topicAvailability_;
  willPayload_ =
      buildAvailabilityJson(nextMessageId(), clock_.epochMs(), false, "lwt");

  if (!mqtt_->connect(clientId_, willTopic_, willPayload_)) {
    return false;
  }
  if (!beginOnlineSession()) {
    return false;
  }
  online_ = true;
  return true;
}

// ---- Inbound commands and liveness ------------------------------------------

// Returns false when MQTT must be torn down and retried.
bool App::processInbound(const IMqttTransport::Inbound& inbound) {
  if (inbound.topic == topicConfig_) {
    return handleConfigMessage(inbound.payload);
  }
  if (inbound.topic == topicAutomation_) {
    return handleAutomationMessage(inbound.payload);
  }
  if (inbound.topic != topicCommand_) {
    Serial.printf(
        "[rx] non-command topic (%s, %u bytes) ignored after liveness refresh\n",
        inbound.topic.c_str(),
        static_cast<unsigned>(inbound.payload.size()));
    return true;
  }

  CommandHandler::Batch batch =
      handler_->onCommand(inbound.payload, clock_.epochMs());
  if (batch.executeFan) {
    if (batch.replies.size() != 1 ||
        batch.replies[0].channel != PublishChannel::CommandAck) {
      Serial.println("[cmd] internal error: invalid handler batch");
      handler_->abortPending();
      return false;
    }
    // Ordering contract: ACK accepted=true stage=received is handed to MQTT
    // (QoS1 PUBACK received for the publish) before the GPIO changes.
    if (!publishMessage(batch.replies[0].channel, batch.replies[0].payload)) {
      handler_->abortPending();
      return false;
    }

    const bool gpioOk = fan_.setPower(batch.fanPower);
    CommandHandler::Batch completion =
        handler_->completeFanExecution(gpioOk, clock_.epochMs());
    if (!publishBatch(completion.replies)) {
      // The command is already cached (and on success the GPIO/state already
      // changed). Reconnect republishes state and duplicate commands replay
      // the cached replies without driving the fan again.
      return false;
    }
    Serial.printf("[cmd] fan.setPower(%s) %s; result%s published\n",
                  batch.fanPower ? "true" : "false",
                  gpioOk ? "executed" : "FAILED",
                  gpioOk ? " + full state" : " failure");
    return true;
  }

  if (batch.replies.empty()) {
    Serial.printf(
        "[cmd] ignored (%u bytes): malformed envelope or handler busy\n",
        static_cast<unsigned>(inbound.payload.size()));
    return true;
  }

  // Rejections and cached replays need no execution.
  if (!publishBatch(batch.replies)) {
    return false;
  }
  return true;
}

// Applies only strictly newer config versions (ConfigController enforces
// that), persists through ConfigStore, and correlates config_applied with the
// inbound config envelope messageId. Nothing is applied when persistence fails.
bool App::handleConfigMessage(const std::string& payload) {
  ConfigDecision decision = configController_->accept(payload);
  if (!decision.acknowledge) {
    Serial.printf(
        "[config] ignored (%u bytes): invalid envelope or missing messageId\n",
        static_cast<unsigned>(payload.size()));
    return true;
  }

  const std::string correlationId = inboundMessageId(payload);
  if (correlationId.empty()) {
    Serial.println("[config] internal error: accepted config has no messageId");
    return false;
  }

  if (decision.success && decision.changed) {
    runtimeConfig_ = decision.current;
    if (telemetryScheduler_) {
      telemetryScheduler_->setIntervalMs(runtimeConfig_.telemetryIntervalMs);
    }
    Serial.printf(
        "[config] applied configVersion=%lu telemetryIntervalMs=%lu "
        "heartbeatIntervalMs=%lu\n",
        static_cast<unsigned long>(runtimeConfig_.appliedVersion),
        static_cast<unsigned long>(runtimeConfig_.telemetryIntervalMs),
        static_cast<unsigned long>(runtimeConfig_.heartbeatIntervalMs));
  } else if (decision.success) {
    Serial.printf(
        "[config] duplicate/older version acknowledged; appliedVersion=%lu "
        "unchanged\n",
        static_cast<unsigned long>(runtimeConfig_.appliedVersion));
  } else {
    Serial.printf("[config] apply failed (%s): %s; keeping appliedVersion=%lu\n",
                  decision.errorCode.c_str(), decision.errorMessage.c_str(),
                  static_cast<unsigned long>(runtimeConfig_.appliedVersion));
  }

  const std::string event = buildConfigAppliedJson(
      nextMessageId(), correlationId, clock_.epochMs(), decision.reportedVersion,
      decision.success, decision.errorMessage);
  return publishMessage(PublishChannel::Event, event);
}

// Applies a retained DEVICE-engine snapshot. The controller only swaps the
// snapshot after validation and NVS persistence succeed; this method then
// emits automation_applied (top-level correlationId = inbound messageId) and
// any automation_executed events produced by immediate cached evaluation.
bool App::handleAutomationMessage(const std::string& payload) {
  if (!automationController_ || !automationExecutor_) {
    return true;
  }
  const DeviceState stateBefore = state_;
  const AutomationDecision decision = automationController_->accept(
      payload, clock_.millis(),
      [this](const AutomationAction& action) {
        return automationExecutor_->execute(action);
      });
  if (!decision.acknowledge) {
    Serial.printf(
        "[automation] ignored (%u bytes): invalid envelope, wrong type or "
        "missing messageId/automationVersion\n",
        static_cast<unsigned>(payload.size()));
    return true;
  }

  if (decision.success && decision.changed) {
    Serial.printf(
        "[automation] applied automationVersion=%lld rules=%u and reset "
        "runtime\n",
        static_cast<long long>(decision.reportedVersion),
        static_cast<unsigned>(automationController_->snapshot().rules.size()));
  } else if (decision.success) {
    Serial.printf(
        "[automation] duplicate/older snapshot acknowledged; "
        "automationVersion=%lld unchanged (no reset, no replay)\n",
        static_cast<long long>(decision.reportedVersion));
  } else {
    Serial.printf(
        "[automation] apply failed (%s): %s; keeping automationVersion=%lld\n",
        decision.errorCode.c_str(), decision.errorMessage.c_str(),
        static_cast<long long>(automationController_->snapshot().automationVersion));
  }

  const std::string applied = buildAutomationAppliedJson(
      nextMessageId(), decision.messageId, clock_.epochMs(),
      decision.reportedVersion,
      decision.success, decision.errorMessage);
  if (!publishMessage(PublishChannel::Event, applied)) {
    return false;
  }
  if (!decision.success || !decision.changed) {
    return true;
  }

  if (!publishAutomationOutcomes(decision.outcomes)) {
    return false;
  }
  if (deviceStateChanged(stateBefore, state_)) {
    const std::string state =
        buildStateJson(nextMessageId(), clock_.epochMs(), state_);
    if (!publishMessage(PublishChannel::State, state)) {
      return false;
    }
  }
  return true;
}

bool App::publishAutomationOutcomes(
    const std::vector<AutomationOutcome>& outcomes) {
  if (!online_) {
    return true;
  }
  for (const AutomationOutcome& outcome : outcomes) {
    const std::string event = buildAutomationExecutedJson(
      nextMessageId(), clock_.epochMs(), outcome.ruleId, outcome.ruleVersion,
        outcome.edge, outcome.success, outcome.errorCode,
        outcome.errorMessage);
    if (!publishMessage(PublishChannel::Event, event)) {
      return false;
    }
    Serial.printf(
        "[automation] rule=%s v%lld edge=%s success=%s%s%s\n",
        outcome.ruleId.c_str(), static_cast<long long>(outcome.ruleVersion),
        outcome.edge == AutomationEdge::Activated ? "activated" : "deactivated",
        outcome.success ? "true" : "false",
        outcome.success ? "" : " error=",
        outcome.success ? "" : outcome.errorCode.c_str());
  }
  return true;
}

bool App::drainInboundQueue() {
  IMqttTransport::Inbound inbound;
  std::size_t processed = 0;
  while (processed < kMaxInboundPerLoop && mqtt_->popInbound(inbound)) {
    ++processed;
    if (!processInbound(inbound)) {
      return false;
    }
  }
  return true;
}

bool App::serviceHeartbeatIfDue(uint32_t tick) {
  if (static_cast<uint32_t>(tick - lastHeartbeatMs_) <
      runtimeConfig_.heartbeatIntervalMs) {
    return true;
  }
  lastHeartbeatMs_ = tick;
  const std::string heartbeat =
      buildHeartbeatJson(nextMessageId(), clock_.epochMs(), clock_.uptimeMs());
  return publishMessage(PublishChannel::Event, heartbeat);
}

// Three front-panel buttons drive the shared LocalPanel state machine. The
// OLED is also refreshed here (at most every 200 ms) so it keeps showing
// sensor data when Wi-Fi/MQTT is unavailable. A confirmed local change edits
// state_ directly and publishes a fresh state snapshot when online.
bool App::serviceLocalPanel(uint32_t tick) {
  bool refreshDisplay = false;
  const std::array<bool, 3> pressed = buttons_.poll(tick);
  for (std::size_t i = 0; i < pressed.size(); ++i) {
    if (!pressed[i]) {
      continue;
    }
    const PanelAction action = localPanel_.onButton(
        static_cast<PanelButton>(i), tick, state_);
    if (action.clearProvisioning) {
      Serial.println("[panel] B1 confirmed: clearing Wi-Fi/MQTT configuration");
      if (!provisioningStore_.clear()) {
        Serial.println(
            "[panel] NVS clear/read-back verification failed; configuration "
            "not changed");
        refreshDisplay = true;
        continue;
      }
      localPanel_.reset();
      activeNetwork_ = ProvisioningConfig{};
      enterProvisioningMode();
      ambientLight_.apply(state_);
      lastPanelDisplayMs_ = tick;
      oled_.showLines(
          buildPanelLines(state_, lastSensorSnapshot_, localPanel_));
      return true;
    }

    if (action.stateChanged) {
      Serial.printf(
          "[panel] state ambientPower=%s brightness=%u rgb=%u,%u,%u\n",
          state_.ambientPower ? "on" : "off",
          static_cast<unsigned>(state_.ambientBrightness),
          static_cast<unsigned>(state_.ambientRed),
          static_cast<unsigned>(state_.ambientGreen),
          static_cast<unsigned>(state_.ambientBlue));
      ambientLight_.apply(state_);
      if (online_) {
        const std::string state =
            buildStateJson(nextMessageId(), clock_.epochMs(), state_);
        if (!publishMessage(PublishChannel::State, state)) {
          return false;
        }
      }
    }
    if (action.stateChanged || action.pageChanged) {
      refreshDisplay = true;
    }
  }
  if (localPanel_.tick(tick)) {
    refreshDisplay = true;
  }
  ambientLight_.apply(state_);
  if (refreshDisplay ||
      static_cast<uint32_t>(tick - lastPanelDisplayMs_) >= 200) {
    lastPanelDisplayMs_ = tick;
    oled_.showLines(
        buildPanelLines(state_, lastSensorSnapshot_, localPanel_));
  }
  return true;
}

// Local sampling and DEVICE automation run regardless of connectivity. One
// sample is in flight at a time; telemetry/sensor_fault events are published
// only in an online session, with no buffering or catch-up after an outage.
bool App::serviceTelemetry(uint32_t tick) {
  if (!telemetryScheduler_) {
    return true;
  }
  if (!telemetryInFlight_ && telemetryScheduler_->due(tick)) {
    telemetryScheduler_->markStarted(tick);
    telemetryInFlight_ = sensors_.startSample(tick);
  }
  if (!telemetryInFlight_) {
    return true;
  }

  SensorSnapshot snapshot{};
  if (!sensors_.poll(tick, snapshot)) {
    return true;
  }
  telemetryInFlight_ = false;
  lastSensorSnapshot_ = snapshot;

  // Local automation consumes the fresh snapshot even while offline. Invalid
  // readings are ignored by the controller, leaving runtime state unchanged.
  const DeviceState stateBefore = state_;
  std::vector<AutomationOutcome> outcomes;
  if (automationController_) {
    outcomes = automationController_->onSample(
        snapshot, tick, [this](const AutomationAction& action) {
          return automationExecutor_->execute(action);
        });
  }
  if (!online_) {
    return true;
  }

  const std::string telemetry =
      buildTelemetryJson(nextMessageId(), clock_.epochMs(), snapshot);
  if (!publishMessage(PublishChannel::Telemetry, telemetry)) {
    return false;
  }

  for (std::size_t i = 0; i < kMetricCount; ++i) {
    const Metric metric = static_cast<Metric>(i);
    const MetricReading& reading = snapshot[i];
    if (reading.valid || !sensorFaultLimiter_.isAllowed(metric, tick)) {
      continue;
    }
    const std::string fault = buildSensorFaultJson(
        nextMessageId(), clock_.epochMs(), metric, reading.faultCode,
        reading.faultMessage);
    if (!publishMessage(PublishChannel::Event, fault)) {
      return false;
    }
    sensorFaultLimiter_.mark(metric, tick);
  }

  if (!publishAutomationOutcomes(outcomes)) {
    return false;
  }
  if (deviceStateChanged(stateBefore, state_)) {
    const std::string state =
        buildStateJson(nextMessageId(), clock_.epochMs(), state_);
    if (!publishMessage(PublishChannel::State, state)) {
      return false;
    }
  }
  return true;
}

void App::scheduleReconnect() {
  const ReconnectPlan plan =
      reconnect_.scheduleAfterFailure(clock_.millis(), clock_.randomUint32());
  online_ = false;
  Serial.printf(
      "[mqtt] reconnect in %lu ms (next backoff %lu ms, jitter=%lu ms)\n",
      static_cast<unsigned long>(plan.delayMs),
      static_cast<unsigned long>(plan.nextBackoffMs),
      static_cast<unsigned long>(plan.jitterMs));
}

void App::failTransport(const char* where) {
  Serial.printf("[mqtt] connection lost (%s); closing and backing off\n", where);
  mqtt_->close(false);
  scheduleReconnect();
}

void App::runOnlineLoop(uint32_t tick) {
  if (!drainInboundQueue()) {
    failTransport("publish while processing inbound");
    return;
  }
  // A 200 ms poll is far below the 30 s keepalive and lets heartbeat run on
  // time; wolfMQTT reschedules its PINGREQ at the start of each wait call.
  const IMqttTransport::PollResult result =
      mqtt_->poll(static_cast<int>(config_.mqttTuning.pollTimeoutMs));
  if (result == IMqttTransport::PollResult::kError) {
    failTransport("mqtt wait");
    return;
  }
  if (result == IMqttTransport::PollResult::kMessage) {
    if (!drainInboundQueue()) {
      failTransport("publish while processing inbound");
      return;
    }
  }
  if (!serviceHeartbeatIfDue(clock_.millis())) {
    failTransport("heartbeat publish");
    return;
  }
  if (!serviceTelemetry(clock_.millis())) {
    failTransport("telemetry publish");
  }
  (void)tick;
}

// ---- Local provisioning and serial recovery ---------------------------------

// The selected ProvisioningConfig is moved into activeNetwork_ once. AppConfig
// keeps only views into those stable strings; credentials are never logged.
void App::applyNetworkConfig(ProvisioningConfig network, const char* source) {
  activeNetwork_ = std::move(network);
  config_.wifi = WifiConfig{activeNetwork_.wifiSsid.c_str(),
                            activeNetwork_.wifiPassword.c_str(),
                            activeNetwork_.sntpServer.c_str()};
  config_.emqxBroker =
      EmqxBrokerConfig{activeNetwork_.brokerHost.c_str(),
                       activeNetwork_.brokerPort,
                       activeNetwork_.brokerUsername.c_str(),
                       activeNetwork_.brokerPassword.c_str()};
  config_.device.id = activeNetwork_.deviceId.c_str();
  Serial.printf(
      "[config] active source=%s deviceId=%s EMQX broker=%s:%u "
      "(credentials hidden)\n",
      source != nullptr ? source : "unknown", config_.device.id,
      config_.emqxBroker.host,
      static_cast<unsigned>(config_.emqxBroker.port));
}

void App::enterProvisioningMode() {
  if (mqtt_) {
    mqtt_->close(false);
    mqtt_.reset();
  }
  wifiLink_.reset();
  online_ = false;
  telemetryInFlight_ = false;
  sensors_.cancelSample();
  if (provisioningSession_.active()) {
    provisioningSession_.end();
  }
  if (provisioningPortal_.isRunning()) {
    provisioningPortal_.end();
  }
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
  if (provisioningApName_.empty()) {
    provisioningApName_ = makeSetupApName();
  }
  provisioningMode_ = true;
  startProvisioningPortal();
}

void App::startProvisioningPortal() {
  const bool hasCurrentConfig =
      !activeNetwork_.wifiSsid.empty() || !activeNetwork_.brokerHost.empty() ||
      !activeNetwork_.deviceId.empty();
  provisioningPortal_.setFormPrefill(activeNetwork_, hasCurrentConfig);
  if (provisioningSession_.begin(provisioningApName_)) {
    Serial.printf(
        "[provision] SoftAP SSID=%s (open, local setup only); open %s in a "
        "browser\n",
        provisioningPortal_.accessPointName().c_str(),
        provisioningPortal_.portalUrl().c_str());
    Serial.println(
        "[provision] submit Wi-Fi + EMQX broker settings, or type 'clear' / "
        "'reboot' over serial");
    return;
  }
  provisioningRetryAtMs_ = clock_.millis() + 3000;
  Serial.printf("[provision] setup portal failed to start (%s); retrying in 3 s\n",
                provisioningSession_.lastError().c_str());
}

void App::serviceProvisioningLoop() {
  if (!provisioningSession_.active()) {
    if (static_cast<int32_t>(clock_.millis() - provisioningRetryAtMs_) >= 0) {
      startProvisioningPortal();
    }
    delay(5);
    return;
  }
  provisioningSession_.poll();
  if (provisioningSession_.restartDue()) {
    Serial.println("[provision] restarting to apply the saved configuration");
    Serial.flush();
    delay(50);
    ESP.restart();
    return;
  }
  delay(2);
}

void App::serviceConsole() {
  while (Serial.available() > 0) {
    const int value = Serial.read();
    if (value < 0) {
      break;
    }
    if (value == '\r') {
      continue;
    }
    if (value == '\n') {
      if (consoleLineOverflow_) {
        Serial.println("[console] command too long; ignored (type 'help')");
      } else if (!consoleLine_.empty()) {
        handleConsoleCommand(normalizeConsoleCommand(consoleLine_));
      }
      consoleLine_.clear();
      consoleLineOverflow_ = false;
      continue;
    }
    if (consoleLine_.size() < kConsoleLineMaxBytes) {
      consoleLine_.push_back(static_cast<char>(value));
    } else {
      consoleLineOverflow_ = true;
    }
  }
}

void App::handleConsoleCommand(const std::string& command) {
  if (command.empty()) {
    return;
  }
  if (command == "help") {
    Serial.println(
        "[console] help | status | provision (start SoftAP setup) | clear "
        "(erase network config) | reboot");
    return;
  }
  if (command == "status") {
    printStatus();
    return;
  }
  if (command == "provision") {
    if (provisioningSession_.active()) {
      Serial.printf("[provision] already active: SSID=%s URL=%s\n",
                    provisioningPortal_.accessPointName().c_str(),
                    provisioningPortal_.portalUrl().c_str());
      return;
    }
    Serial.println("[provision] leaving normal mode for local setup");
    enterProvisioningMode();
    return;
  }
  if (command == "clear") {
    if (provisioningSession_.active()) {
      if (provisioningSession_.restartScheduled()) {
        Serial.println(
            "[provision] restart already pending; configuration is locked");
        return;
      }
      const ProvisioningResponse response = provisioningSession_.onClear();
      Serial.printf("[provision] %s\n", response.message.c_str());
      return;
    }
    if (!provisioningStore_.clear()) {
      Serial.println(
          "[provision] NVS clear/read-back verification failed; configuration "
          "not changed");
      return;
    }
    Serial.println("[provision] NVS network configuration cleared");
    activeNetwork_ = ProvisioningConfig{};
    enterProvisioningMode();
    return;
  }
  if (command == "reboot") {
    Serial.println("[console] rebooting");
    Serial.flush();
    delay(100);
    ESP.restart();
    return;
  }
  Serial.println("[console] unknown command; type 'help'");
}

void App::printStatus() {
  if (provisioningMode_ || provisioningSession_.active()) {
    Serial.printf(
        "[status] provisioning=%s restartPending=%s SoftAP=%s URL=%s "
        "lastError=%s\n",
        provisioningSession_.active() ? "active" : "retrying",
        provisioningSession_.restartScheduled() ? "yes" : "no",
        provisioningPortal_.accessPointName().c_str(),
        provisioningPortal_.portalUrl().c_str(),
        provisioningSession_.lastError().c_str());
    return;
  }
  Serial.printf(
      "[status] online=%s deviceId=%s EMQX broker=%s:%u wifi=%s "
      "brokerUsername=%s credentials=hidden\n",
      online_ ? "yes" : "no",
      config_.device.id != nullptr ? config_.device.id : "",
      config_.emqxBroker.host != nullptr ? config_.emqxBroker.host : "",
      static_cast<unsigned>(config_.emqxBroker.port),
      activeNetwork_.wifiSsid.empty() ? "missing" : "configured",
      activeNetwork_.brokerUsername.empty() ? "none" : "configured");
}

}  // namespace app
