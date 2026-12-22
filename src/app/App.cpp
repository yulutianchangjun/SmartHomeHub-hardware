#include <Arduino.h>
#include <ArduinoJson.h>

#include "app/App.h"

#ifndef WOLFMQTT_V5
#error "This firmware requires wolfMQTT with WOLFMQTT_V5 enabled (MQTT 5.0)."
#endif

#include <esp_random.h>
#include <esp_timer.h>
#include <sys/time.h>
#include <wolfmqtt/version.h>

#include <cstddef>
#include <utility>

namespace app {
namespace {

constexpr std::size_t kMaxInboundPerLoop = 4;

int64_t nowMs() {
  struct timeval tv {};
  gettimeofday(&tv, nullptr);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

uint64_t uptimeMs() {
  return static_cast<uint64_t>(esp_timer_get_time() / 1000);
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
  static App instance;
  return instance;
}

App::App()
    : config_(kAppConfig),
      fan_(config_.hardware.fanGpio, config_.hardware.buzzerGpio),
      wifiTime_(config_.wifi, config_.mqttTuning.wifiKickIntervalMs),
      mqtt_(config_.mqtt, config_.mqttTuning) {}

std::string App::makeUuidV4() {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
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
  Serial.printf("SmartEnvHub Phase 4 firmware %s\n",
                config_.device.firmwareVersion);

  fan_.begin();

  std::string configError;
  if (!validateConfig(config_, configError)) {
    Serial.printf("[config] %s\n", configError.c_str());
    Serial.println(
        "[config] Missing/invalid configuration. Copy include/secrets.example.h "
        "to include/secrets.h or provide the APP_* environment variables, then "
        "rebuild.");
    Serial.println(
        "[config] Network and MQTT are disabled; fan and buzzer remain safely "
        "LOW.");
    while (true) {
      delay(1000);
    }
  }

  sensors_.begin(config_.sensors);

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
      new TelemetryScheduler(runtimeConfig_.telemetryIntervalMs, millis()));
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
  Serial.printf("[mqtt] broker=%s:%u MQTT 5.0 via wolfMQTT %s (WOLFMQTT_V5)\n",
                config_.mqtt.host,
                static_cast<unsigned>(config_.mqtt.port),
                LIBWOLFMQTT_VERSION_STRING);

  const uint32_t now = millis();
  wifiTime_.begin(now);
  nextMqttAttemptMs_ = now;
  backoffMs_ = config_.mqttTuning.reconnectInitialMs;
}

void App::loop() {
  const uint32_t tick = millis();
  const WifiTime::Events net = wifiTime_.poll(tick);

  if (!net.connected) {
    if (online_ || mqtt_.isInitialized()) {
      Serial.println("[wifi] link lost; closing MQTT session");
      mqtt_.close(false);
      telemetryInFlight_ = false;
      sensors_.cancelSample();
    }
    online_ = false;
    if (net.linkLost) {
      backoffMs_ = config_.mqttTuning.reconnectInitialMs;
    }
    // DEVICE automation is local: sampling and rule evaluation continue
    // without Wi-Fi/MQTT. Online-only publishing is skipped by serviceTelemetry.
    serviceTelemetry(tick);
    delay(5);
    return;
  }

  if (net.linkUp) {
    nextMqttAttemptMs_ = tick;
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

  if (static_cast<int32_t>(tick - nextMqttAttemptMs_) >= 0) {
    Serial.println("[mqtt] attempting connection...");
    if (startMqttAttempt()) {
      wifiTime_.noteHealthy(millis());
    } else {
      mqtt_.close(false);
      scheduleReconnect();
    }
  }

  serviceTelemetry(millis());
  delay(5);
}

bool App::publishMessage(PublishChannel channel, const std::string& payload) {
  if (!mqtt_.isConnected()) {
    Serial.println("[mqtt] publish skipped: not connected");
    return false;
  }
  const std::string topic = topics_->topicFor(channel);
  return mqtt_.publish(topic, payload, isRetainedChannel(channel));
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
  return mqtt_.subscribe(filters);
}

bool App::beginOnlineSession() {
  if (!subscribeRequiredTopics()) {
    return false;
  }

  const int64_t timestamp = nowMs();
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

  lastHeartbeatMs_ = millis();
  if (telemetryScheduler_) {
    telemetryScheduler_->reset(lastHeartbeatMs_);
  }
  telemetryInFlight_ = false;
  sensors_.cancelSample();
  backoffMs_ = config_.mqttTuning.reconnectInitialMs;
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
  willPayload_ = buildAvailabilityJson(nextMessageId(), nowMs(), false, "lwt");

  if (!mqtt_.connect(clientId_, willTopic_, willPayload_)) {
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
bool App::processInbound(const MqttTransport::Inbound& inbound) {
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

  CommandHandler::Batch batch = handler_->onCommand(inbound.payload, nowMs());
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
        handler_->completeFanExecution(gpioOk, nowMs());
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
      nextMessageId(), correlationId, nowMs(), decision.reportedVersion,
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
      payload, millis(),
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
      nextMessageId(), decision.messageId, nowMs(), decision.reportedVersion,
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
        buildStateJson(nextMessageId(), nowMs(), state_);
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
        nextMessageId(), nowMs(), outcome.ruleId, outcome.ruleVersion,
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
  MqttTransport::Inbound inbound;
  std::size_t processed = 0;
  while (processed < kMaxInboundPerLoop && mqtt_.popInbound(inbound)) {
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
      buildHeartbeatJson(nextMessageId(), nowMs(), uptimeMs());
  return publishMessage(PublishChannel::Event, heartbeat);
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
      buildTelemetryJson(nextMessageId(), nowMs(), snapshot);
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
        nextMessageId(), nowMs(), metric, reading.faultCode,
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
        buildStateJson(nextMessageId(), nowMs(), state_);
    if (!publishMessage(PublishChannel::State, state)) {
      return false;
    }
  }
  return true;
}

void App::scheduleReconnect() {
  const MqttTuning& tuning = config_.mqttTuning;
  uint32_t base = backoffMs_;
  if (base < tuning.reconnectInitialMs) {
    base = tuning.reconnectInitialMs;
  }
  if (base > tuning.reconnectMaxMs) {
    base = tuning.reconnectMaxMs;
  }
  const uint32_t jitterSpan = base / 4;
  const uint32_t jitter =
      jitterSpan > 0 ? (esp_random() % (jitterSpan + 1)) : 0;
  const uint32_t delayMs = base - jitter;  // 0.75..1.0 x base
  nextMqttAttemptMs_ = millis() + delayMs;
  backoffMs_ = base > (tuning.reconnectMaxMs / 2) ? tuning.reconnectMaxMs
                                                   : base * 2;
  online_ = false;
  Serial.printf(
      "[mqtt] reconnect in %lu ms (next backoff %lu ms, jitter=%lu ms)\n",
      static_cast<unsigned long>(delayMs),
      static_cast<unsigned long>(backoffMs_),
      static_cast<unsigned long>(jitter));
}

void App::failTransport(const char* where) {
  Serial.printf("[mqtt] connection lost (%s); closing and backing off\n", where);
  mqtt_.close(false);
  scheduleReconnect();
}

void App::runOnlineLoop(uint32_t tick) {
  if (!drainInboundQueue()) {
    failTransport("publish while processing inbound");
    return;
  }
  // A 200 ms poll is far below the 30 s keepalive and lets heartbeat run on
  // time; wolfMQTT reschedules its PINGREQ at the start of each wait call.
  const MqttTransport::PollResult result =
      mqtt_.poll(static_cast<int>(config_.mqttTuning.pollTimeoutMs));
  if (result == MqttTransport::PollResult::kError) {
    failTransport("mqtt wait");
    return;
  }
  if (result == MqttTransport::PollResult::kMessage) {
    if (!drainInboundQueue()) {
      failTransport("publish while processing inbound");
      return;
    }
  }
  if (!serviceHeartbeatIfDue(millis())) {
    failTransport("heartbeat publish");
    return;
  }
  if (!serviceTelemetry(millis())) {
    failTransport("telemetry publish");
  }
  (void)tick;
}

}  // namespace app
