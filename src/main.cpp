#include <Arduino.h>
// Arduino-ESP32 3.x splits its socket layer into this framework library. An
// explicit project include makes PlatformIO's LDF compile and link it so that
// WiFiGeneric.h's own #include "Network.h" resolves.
#include <Network.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <esp_random.h>
#include <esp_sntp.h>  // ESP-IDF's lwIP SNTP status API used below
#include <sys/time.h>
#include <wolfmqtt/mqtt_client.h>
#include <wolfmqtt/version.h>

#ifndef WOLFMQTT_V5
#error "The firmware must be built with WOLFMQTT_V5 (lib/wolfMQTT/src/wolfmqtt/options.h)."
#endif

#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <utility>

#include "app/app_config.h"
#include "app/CommandHandler.hpp"
#include "app/Protocol.hpp"

// Pin mapping is fixed by docs/hardware/GPIO_MAPPING.md. In particular this
// firmware never configures, reads or writes GPIO12 (the B3 strapping pin).
static_assert(APP_FAN_GPIO == 26, "Fan GPIO must be 26 per GPIO_MAPPING.md");
static_assert(APP_BUZZER_GPIO == 25, "Buzzer GPIO must be 25 per GPIO_MAPPING.md");
static_assert(APP_FAN_GPIO != 12 && APP_BUZZER_GPIO != 12,
              "GPIO12 is reserved and must not be initialized");
static_assert(APP_HEARTBEAT_INTERVAL_MS >= 5000UL &&
                  APP_HEARTBEAT_INTERVAL_MS <= 600000UL,
              "Heartbeat interval must stay in the documented 5s..10min range");

namespace {

constexpr int kMqttKeepaliveSeconds = 30;
constexpr int kMqttNetworkTimeoutMs = 15000;
constexpr int kMqttConnectTimeoutMs = 25000;
constexpr int kMqttBufferBytes = 8192;
constexpr int kMqttPollTimeoutMs = 200;
constexpr uint32_t kReconnectInitialMs = 1000;
constexpr uint32_t kReconnectMaxMs = 60000;
constexpr size_t kMaxQueuedInbound = 8;
constexpr uint32_t kWifiKickIntervalMs = 15000;
constexpr time_t kMinValidEpochSeconds = static_cast<time_t>(app::kMinEpochMs / 1000);

struct Inbound {
  std::string topic;
  std::string payload;
};

std::unique_ptr<app::Topics> gTopics;
std::unique_ptr<app::CommandHandler> gHandler;
app::DeviceState gState;

std::string gClientId;
std::string gTopicCommand;
std::string gTopicConfig;
std::string gTopicAutomation;
std::string gTopicAvailability;
std::string gBrokerHost;
std::string gWillTopic;
std::string gWillPayload;
std::string gBootId;
uint16_t gBrokerPort = 1883;

// wolfMQTT is synchronous and runs only in the Arduino loop task. There is no
// MQTT worker task, so the state below needs no locks or atomics.
WiFiClient gNet;
MqttClient gMqtt {};
MqttNet gMqttNet {};
alignas(8) byte gTxBuf[kMqttBufferBytes];
alignas(8) byte gRxBuf[kMqttBufferBytes];
bool gMqttInitialized = false;
bool gMqttConnected = false;
bool gMqttOnline = false;
uint16_t gNextPacketId = 0;

uint32_t gBackoffMs = kReconnectInitialMs;
uint32_t gNextMqttAttemptMs = 0;
uint32_t gLastWifiKickMs = 0;
uint32_t gLastHeartbeatMs = 0;
uint32_t gLastInboundAtMs = 0;
bool gWifiWasUp = false;
bool gTimeSynced = false;
bool gOnlineAnnounced = false;
bool gBootEventSent = false;

std::deque<Inbound> gInbound;

// Only touched while MqttClient_WaitMessage / publish waits decode a packet.
bool gRxActive = false;
bool gRxTooLarge = false;
std::string gRxTopic;
std::string gRxPayload;
uint32_t gRxExpected = 0;
uint32_t gRxReceived = 0;

bool gRxGotCompleteMessage();

std::string makeUuidV4() {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
  return app::formatUuidV4(bytes);
}

// Every outbound application message gets a fresh UUID-based messageId. This
// includes every CONNECT's LWT payload and every publish retry built by the
// command handler; two messages never intentionally share the same id.
std::string nextMessageId() { return "esp32-" + makeUuidV4(); }

int64_t nowMs() {
  struct timeval tv {};
  gettimeofday(&tv, nullptr);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

uint64_t uptimeMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }

uint16_t nextPacketId() {
  ++gNextPacketId;
  if (gNextPacketId == 0) {
    gNextPacketId = 1;
  }
  return gNextPacketId;
}

const char* mqttRcText(int rc) { return MqttClient_ReturnCodeToString(rc); }

void initSafetyOutputs() {
  // Write LOW before enabling each output latch. GPIO26 has an external
  // pull-down (fan defaults off). GPIO25 drives an active buzzer through an
  // NPN stage and has no external pull-down, so silence it as early as
  // possible. Both pins are then actively held LOW.
  digitalWrite(APP_BUZZER_GPIO, LOW);
  pinMode(APP_BUZZER_GPIO, OUTPUT);
  digitalWrite(APP_BUZZER_GPIO, LOW);
  digitalWrite(APP_FAN_GPIO, LOW);
  pinMode(APP_FAN_GPIO, OUTPUT);
  digitalWrite(APP_FAN_GPIO, LOW);

  Serial.printf(
      "[gpio] outputs ready: fan=GPIO%d LOW (off), buzzer=GPIO%d LOW (off); GPIO12 untouched\n",
      APP_FAN_GPIO, APP_BUZZER_GPIO);
}

bool setFanPower(bool power) {
  const esp_err_t err = gpio_set_level(static_cast<gpio_num_t>(APP_FAN_GPIO), power ? 1 : 0);
  if (err != ESP_OK) {
    Serial.printf("[gpio] fan write failed: gpio_set_level err=%d\n", static_cast<int>(err));
    return false;
  }
  Serial.printf("[gpio] fan=GPIO%d -> %s\n", APP_FAN_GPIO, power ? "HIGH (on)" : "LOW (off)");
  return true;
}

// Plaintext mqtt://HOST[:PORT] or mqtt://[IPv6][:PORT]. Credentials belong in
// the separate APP_MQTT_USERNAME / APP_MQTT_PASSWORD settings.
bool parseBrokerUri(const char* uri, std::string& host, uint16_t& port) {
  static const char kPrefix[] = "mqtt://";
  if (uri == nullptr || std::strncmp(uri, kPrefix, sizeof(kPrefix) - 1) != 0) {
    return false;
  }
  const char* authority = uri + sizeof(kPrefix) - 1;
  const char* authorityEnd = authority + std::strcspn(authority, "/?#");
  if (authorityEnd == authority) {
    return false;
  }
  // A trailing slash is harmless; paths, queries and fragments are rejected.
  if (*authorityEnd != '\0' &&
      !(authorityEnd[0] == '/' && authorityEnd[1] == '\0')) {
    return false;
  }

  const std::string value(authority, static_cast<size_t>(authorityEnd - authority));
  if (value.find('@') != std::string::npos) {
    return false;
  }

  std::string parsedHost;
  uint32_t parsedPort = 1883;
  const char* portText = nullptr;
  size_t portLength = 0;

  if (value[0] == '[') {
    const size_t close = value.find(']');
    if (close == std::string::npos || close <= 1) {
      return false;
    }
    parsedHost = value.substr(1, close - 1);
    if (close + 1 < value.size()) {
      if (value[close + 1] != ':') {
        return false;
      }
      portText = value.c_str() + close + 2;
      portLength = value.size() - close - 2;
    }
  } else {
    const size_t colon = value.rfind(':');
    if (colon != std::string::npos) {
      if (value.find(':') != colon) {
        return false;  // Bare IPv6 literals need brackets when a port is present.
      }
      parsedHost = value.substr(0, colon);
      portText = value.c_str() + colon + 1;
      portLength = value.size() - colon - 1;
    } else {
      parsedHost = value;
    }
  }

  if (parsedHost.empty() || parsedHost.size() > 253 ||
      parsedHost.find_first_of(" \t\r\n") != std::string::npos) {
    return false;
  }
  if (portText != nullptr) {
    if (portLength == 0 || portLength > 5) {
      return false;
    }
    uint32_t number = 0;
    for (size_t i = 0; i < portLength; ++i) {
      const char ch = portText[i];
      if (ch < '0' || ch > '9') {
        return false;
      }
      number = number * 10 + static_cast<uint32_t>(ch - '0');
    }
    if (number == 0 || number > 65535) {
      return false;
    }
    parsedPort = number;
  }

  host = parsedHost;
  port = static_cast<uint16_t>(parsedPort);
  return true;
}

bool configurationIsValid() {
  if (APP_WIFI_SSID[0] == '\0') {
    Serial.println("[config] APP_WIFI_SSID is empty");
    return false;
  }
  if (APP_SNTP_SERVER[0] == '\0') {
    Serial.println("[config] APP_SNTP_SERVER is empty");
    return false;
  }
  if (!parseBrokerUri(APP_MQTT_URI, gBrokerHost, gBrokerPort)) {
    Serial.println(
        "[config] APP_MQTT_URI must be plaintext mqtt://HOST[:PORT] (this build has no TLS trust configuration)");
    return false;
  }
  if (!app::isValidDeviceId(APP_DEVICE_ID)) {
    Serial.printf("[config] invalid APP_DEVICE_ID '%s'\n", APP_DEVICE_ID);
    return false;
  }
  return true;
}

void fatalConfigurationStop() {
  Serial.println(
      "[config] Missing/invalid configuration. Copy include/secrets.example.h to include/secrets.h or provide the APP_* environment variables, then rebuild.");
  Serial.println("[config] Network and MQTT are disabled; fan and buzzer remain safely LOW.");
  while (true) {
    delay(1000);
  }
}

void resetRxAssembly() {
  gRxActive = false;
  gRxTooLarge = false;
  gRxExpected = 0;
  gRxReceived = 0;
  gRxTopic.clear();
  gRxPayload.clear();
}

void enqueueInbound(Inbound&& message) {
  if (gInbound.size() >= kMaxQueuedInbound) {
    Serial.println("[rx] inbound queue full, dropping oldest message");
    gInbound.pop_front();
  }
  gInbound.push_back(std::move(message));
}

// ---- wolfMQTT transport callbacks -------------------------------------------------

int networkConnect(void* /*context*/, const char* host, word16 port, int timeout_ms) {
  gNet.stop();
  const int connected = gNet.connect(host, static_cast<uint16_t>(port), timeout_ms);
  if (connected <= 0) {
    gNet.stop();
    return MQTT_CODE_ERROR_NETWORK;
  }
  gNet.setTimeout(kMqttNetworkTimeoutMs);
  return MQTT_CODE_SUCCESS;
}

int networkRead(void* /*context*/, byte* buf, int buf_len, int timeout_ms) {
  if (buf == nullptr || buf_len <= 0) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  const uint32_t started = millis();
  const uint32_t waitMs = timeout_ms > 0 ? static_cast<uint32_t>(timeout_ms) : 0;
  for (;;) {
    const int available = gNet.available();
    if (available > 0) {
      const int wanted = buf_len < available ? buf_len : available;
      const int got = gNet.read(buf, static_cast<size_t>(wanted));
      if (got > 0) {
        return got;
      }
    }
    if (WiFi.status() != WL_CONNECTED || !gNet.connected()) {
      return MQTT_CODE_ERROR_NETWORK;
    }
    if (static_cast<uint32_t>(millis() - started) >= waitMs) {
      return MQTT_CODE_ERROR_TIMEOUT;
    }
    delay(1);
  }
}

int networkWrite(void* /*context*/, const byte* buf, int buf_len, int /*timeout_ms*/) {
  if (buf == nullptr || buf_len <= 0) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  const int wrote = static_cast<int>(gNet.write(buf, static_cast<size_t>(buf_len)));
  if (wrote <= 0) {
    return gNet.connected() ? MQTT_CODE_ERROR_TIMEOUT : MQTT_CODE_ERROR_NETWORK;
  }
  return wrote;
}

int networkDisconnect(void* /*context*/) {
  gNet.stop();
  return MQTT_CODE_SUCCESS;
}

// wolfMQTT invokes this for inbound PUBLISH packets only. It is called once
// per chunk when the payload is larger than the RX buffer; a successful return
// lets the library send the MQTT QoS1 PUBACK. All application work happens
// outside this callback via gInbound.
int mqttMessageCallback(MqttClient* /*client*/, MqttMessage* message, byte msg_new,
                        byte msg_done) {
  // Any inbound application data refreshes the liveness marker, even if the
  // topic is unknown, the payload is malformed, or it is ultimately ignored.
  gLastInboundAtMs = millis();
  if (message == nullptr) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }

  if (msg_new) {
    gRxTopic.assign(message->topic_name != nullptr ? message->topic_name : "",
                    static_cast<size_t>(message->topic_name_len));
    gRxPayload.clear();
    gRxExpected = message->total_len;
    gRxReceived = 0;
    gRxTooLarge = message->total_len > static_cast<word32>(app::kMaxPayloadBytes);
    gRxActive = true;
  }
  if (!gRxActive) {
    return MQTT_CODE_SUCCESS;
  }
  if (message->total_len != gRxExpected || message->buffer_pos != gRxReceived) {
    Serial.println("[rx] unexpected wolfMQTT fragment sequence; dropping message");
    gRxActive = false;
    return MQTT_CODE_SUCCESS;
  }
  if (message->buffer != nullptr && message->buffer_len > 0 && !gRxTooLarge) {
    gRxPayload.append(reinterpret_cast<const char*>(message->buffer),
                      static_cast<size_t>(message->buffer_len));
  }
  gRxReceived += message->buffer_len;

  if (msg_done || gRxReceived >= gRxExpected) {
    if (gRxGotCompleteMessage()) {
      enqueueInbound(Inbound{gRxTopic, gRxPayload});
    }
    gRxActive = false;
  }
  return MQTT_CODE_SUCCESS;
}

// Kept separate so the completion condition is evaluated in one place.
bool gRxGotCompleteMessage() {
  if (gRxTooLarge) {
    Serial.printf("[rx] dropped oversized payload (%lu bytes, limit %u) on %s\n",
                  static_cast<unsigned long>(gRxExpected),
                  static_cast<unsigned>(app::kMaxPayloadBytes), gRxTopic.c_str());
    return false;
  }
  if (gRxReceived != gRxExpected || gRxTopic.empty()) {
    Serial.printf("[rx] dropped incomplete payload (%lu/%lu bytes)\n",
                  static_cast<unsigned long>(gRxReceived),
                  static_cast<unsigned long>(gRxExpected));
    return false;
  }
  Serial.printf("[rx] received %s (%lu bytes, lastInboundAtMs=%lu)\n", gRxTopic.c_str(),
                static_cast<unsigned long>(gRxExpected),
                static_cast<unsigned long>(gLastInboundAtMs));
  return true;
}

void closeMqttSession(bool graceful) {
  if (gMqttInitialized) {
    if (graceful && gMqttConnected) {
      const int rc = MqttClient_Disconnect(&gMqtt);
      if (rc != MQTT_CODE_SUCCESS) {
        Serial.printf("[mqtt] DISCONNECT send failed rc=%d (%s)\n", rc, mqttRcText(rc));
      }
    }
    MqttClient_NetDisconnect(&gMqtt);
    MqttClient_DeInit(&gMqtt);
    gMqttInitialized = false;
  }
  gNet.stop();
  gMqttConnected = false;
  gMqttOnline = false;
  resetRxAssembly();
  // gInbound deliberately survives reconnects: those MQTT packets were already
  // acknowledged at the protocol layer, so drop them would lose commands.
}

bool initializeMqttClient() {
  std::memset(&gMqtt, 0, sizeof(gMqtt));
  std::memset(&gMqttNet, 0, sizeof(gMqttNet));
  gMqttNet.context = nullptr;
  gMqttNet.connect = &networkConnect;
  gMqttNet.read = &networkRead;
  gMqttNet.write = &networkWrite;
  gMqttNet.disconnect = &networkDisconnect;
  resetRxAssembly();

  const int rc = MqttClient_Init(&gMqtt, &gMqttNet, &mqttMessageCallback, gTxBuf,
                                 static_cast<int>(sizeof(gTxBuf)), gRxBuf,
                                 static_cast<int>(sizeof(gRxBuf)), kMqttNetworkTimeoutMs);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] MqttClient_Init failed rc=%d (%s)\n", rc, mqttRcText(rc));
    return false;
  }
  gMqttInitialized = true;
  return true;
}

// ---- Protocol publishing and session bring-up -------------------------------------

bool publishMessage(app::PublishChannel channel, const std::string& payload) {
  if (!gMqttConnected) {
    Serial.println("[mqtt] publish skipped: not connected");
    return false;
  }
  const std::string topic = gTopics->topicFor(channel);
  if (payload.size() > static_cast<size_t>(kMqttBufferBytes - 1024)) {
    Serial.printf("[mqtt] publish refused: payload too large (%u bytes)\n",
                  static_cast<unsigned>(payload.size()));
    return false;
  }

  MqttPublish publish {};
  publish.qos = MQTT_QOS_1;
  publish.retain = app::isRetainedChannel(channel) ? 1 : 0;
  publish.duplicate = 0;
  publish.packet_id = nextPacketId();
  publish.topic_name = topic.c_str();
  publish.buffer = reinterpret_cast<byte*>(const_cast<char*>(payload.data()));
  publish.total_len = static_cast<word32>(payload.size());
  publish.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;

  const int rc = MqttClient_Publish(&gMqtt, &publish);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] publish failed rc=%d (%s) channel=%s bytes=%u\n", rc, mqttRcText(rc),
                  topic.c_str(), static_cast<unsigned>(payload.size()));
    return false;
  }
  Serial.printf("[mqtt] published qos1 retain=%d packet_id=%u %s (%u bytes)\n",
                static_cast<int>(publish.retain), static_cast<unsigned>(publish.packet_id),
                topic.c_str(), static_cast<unsigned>(payload.size()));
  return true;
}

bool publishBatch(const std::vector<app::OutgoingMessage>& messages) {
  for (const app::OutgoingMessage& message : messages) {
    if (!publishMessage(message.channel, message.payload)) {
      return false;
    }
  }
  return true;
}

bool subscribeRequiredTopics() {
  MqttTopic subscriptions[3] {};
  subscriptions[0].topic_filter = gTopicCommand.c_str();
  subscriptions[0].qos = MQTT_QOS_1;
  subscriptions[1].topic_filter = gTopicConfig.c_str();
  subscriptions[1].qos = MQTT_QOS_1;
  subscriptions[2].topic_filter = gTopicAutomation.c_str();
  subscriptions[2].qos = MQTT_QOS_1;

  MqttSubscribe subscribe {};
  subscribe.packet_id = nextPacketId();
  subscribe.topic_count = 3;
  subscribe.topics = subscriptions;
  const int rc = MqttClient_Subscribe(&gMqtt, &subscribe);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] SUBSCRIBE failed rc=%d (%s)\n", rc, mqttRcText(rc));
    return false;
  }
  for (int i = 0; i < subscribe.topic_count; ++i) {
    if (subscriptions[i].return_code != MQTT_SUBSCRIBE_ACK_CODE_SUCCESS_MAX_QOS1) {
      Serial.printf("[mqtt] subscription rejected or not granted QoS1: %s return_code=0x%02x\n",
                    subscriptions[i].topic_filter,
                    static_cast<unsigned>(subscriptions[i].return_code));
      return false;
    }
    Serial.printf("[mqtt] subscribed qos1 %s\n", subscriptions[i].topic_filter);
  }
  return true;
}

bool beginOnlineSession() {
  if (!subscribeRequiredTopics()) {
    return false;
  }

  const int64_t timestamp = nowMs();
  const char* reason = gOnlineAnnounced ? "reconnect" : "boot";
  const std::string availability = app::buildAvailabilityJson(
      nextMessageId(), timestamp, true, reason);
  if (!publishMessage(app::PublishChannel::Availability, availability)) {
    return false;
  }
  gOnlineAnnounced = true;

  const std::string state = app::buildStateJson(nextMessageId(), timestamp, gState);
  if (!publishMessage(app::PublishChannel::State, state)) {
    return false;
  }

  if (!gBootEventSent) {
    const std::string boot = app::buildDeviceBootJson(
        nextMessageId(), timestamp, gBootId, std::string(APP_FIRMWARE_VERSION));
    if (!publishMessage(app::PublishChannel::Event, boot)) {
      return false;
    }
    gBootEventSent = true;
  }

  gLastHeartbeatMs = millis();
  gBackoffMs = kReconnectInitialMs;
  Serial.printf(
      "[online] availability=online reason=%s, subscriptions active, retained state sent\n",
      reason);
  return true;
}

// Establish a brand-new network + MQTT session. The will payload, including
// its messageId, is built here and never reused by another CONNECT.
bool startMqttAttempt() {
  gWillTopic = gTopicAvailability;
  gWillPayload = app::buildAvailabilityJson(nextMessageId(), nowMs(), false, "lwt");

  if (!initializeMqttClient()) {
    return false;
  }

  int rc = MqttClient_NetConnect(&gMqtt, gBrokerHost.c_str(), gBrokerPort,
                                 kMqttConnectTimeoutMs, 0, nullptr);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] TCP connect to %s:%u failed rc=%d (%s)\n", gBrokerHost.c_str(),
                  static_cast<unsigned>(gBrokerPort), rc, mqttRcText(rc));
    return false;
  }
  Serial.printf("[mqtt] TCP connected %s:%u\n", gBrokerHost.c_str(),
                static_cast<unsigned>(gBrokerPort));

  MqttConnect connect {};
  connect.keep_alive_sec = kMqttKeepaliveSeconds;
  connect.clean_session = 1;
  connect.client_id = gClientId.c_str();
  connect.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;  // MQTT 5.0, never 3.1.1
  connect.username = APP_MQTT_USERNAME[0] != '\0' ? APP_MQTT_USERNAME : nullptr;
  connect.password = APP_MQTT_PASSWORD[0] != '\0' ? APP_MQTT_PASSWORD : nullptr;

  MqttProp* sessionExpiry = MqttClient_PropsAdd(&connect.props);
  if (sessionExpiry == nullptr) {
    Serial.println("[mqtt] failed to allocate Session Expiry Interval property");
    return false;
  }
  sessionExpiry->type = MQTT_PROP_SESSION_EXPIRY_INTERVAL;
  sessionExpiry->data_int = 0;

  MqttMessage will {};
  will.qos = MQTT_QOS_1;
  will.retain = 1;
  will.topic_name = gWillTopic.c_str();
  will.buffer = reinterpret_cast<byte*>(const_cast<char*>(gWillPayload.data()));
  will.total_len = static_cast<word32>(gWillPayload.size());
  will.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;
  connect.enable_lwt = 1;
  connect.lwt_msg = &will;

  rc = MqttClient_Connect(&gMqtt, &connect);
  const byte connAckCode = connect.ack.return_code;
  const byte connAckFlags = connect.ack.flags;
  if (connect.props != nullptr) {
    MqttClient_PropsFree(connect.props);
    connect.props = nullptr;
  }
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] CONNECT failed rc=%d (%s) connack=0x%02x\n", rc, mqttRcText(rc),
                  static_cast<unsigned>(connAckCode));
    return false;
  }

  const int negotiatedProtocol = MqttClient_GetProtocolVersion(&gMqtt);
  if (negotiatedProtocol != MQTT_CONNECT_PROTOCOL_LEVEL_5) {
    Serial.printf("[mqtt] broker negotiated MQTT protocol level %d, refusing (need 5)\n",
                  negotiatedProtocol);
    return false;
  }
  if ((connAckFlags & MQTT_CONNECT_ACK_FLAG_SESSION_PRESENT) != 0) {
    Serial.println("[mqtt] CONNACK illegally reported a resumed session with Clean Start=1");
    return false;
  }

  gMqttConnected = true;
  Serial.printf(
      "[mqtt] CONNECTED protocol=5.0 clean_start=1 session_expiry=0 keepalive=%ds clientId=%s\n",
      kMqttKeepaliveSeconds, gClientId.c_str());

  if (!beginOnlineSession()) {
    return false;
  }
  gMqttOnline = true;
  return true;
}

// ---- Inbound commands and liveness -------------------------------------------------

// Returns false when MQTT must be torn down and retried.
bool processInbound(const Inbound& inbound) {
  if (inbound.topic != gTopicCommand) {
    // config and automation are subscribed so their inbound data participates
    // in liveness, but no remote non-fan capability is implemented in Phase 2.
    Serial.printf("[rx] non-command topic (%s, %u bytes) ignored after liveness refresh\n",
                  inbound.topic.c_str(), static_cast<unsigned>(inbound.payload.size()));
    return true;
  }

  app::CommandHandler::Batch batch = gHandler->onCommand(inbound.payload, nowMs());
  if (batch.executeFan) {
    if (batch.replies.size() != 1 ||
        batch.replies[0].channel != app::PublishChannel::CommandAck) {
      Serial.println("[cmd] internal error: invalid handler batch");
      gHandler->abortPending();
      return false;
    }
    // Ordering contract: ACK accepted=true stage=received is handed to MQTT
    // (QoS1 PUBACK received for the publish) before the GPIO changes.
    if (!publishMessage(batch.replies[0].channel, batch.replies[0].payload)) {
      gHandler->abortPending();
      return false;
    }

    const bool gpio_ok = setFanPower(batch.fanPower);
    app::CommandHandler::Batch completion = gHandler->completeFanExecution(gpio_ok, nowMs());
    if (!publishBatch(completion.replies)) {
      // The command is already cached (and on success the GPIO/state already
      // changed). Reconnect republishes state and duplicate commands replay
      // the cached replies without driving the fan again.
      return false;
    }
    Serial.printf("[cmd] fan.setPower(%s) %s; result%s published\n",
                  batch.fanPower ? "true" : "false", gpio_ok ? "executed" : "FAILED",
                  gpio_ok ? " + full state" : " failure");
    return true;
  }

  if (batch.replies.empty()) {
    Serial.printf("[cmd] ignored (%u bytes): malformed envelope or handler busy\n",
                  static_cast<unsigned>(inbound.payload.size()));
    return true;
  }

  // Rejections and cached replays need no execution.
  if (!publishBatch(batch.replies)) {
    return false;
  }
  return true;
}

bool popInbound(Inbound& out) {
  if (gInbound.empty()) {
    return false;
  }
  out = std::move(gInbound.front());
  gInbound.pop_front();
  return true;
}

bool drainInboundQueue() {
  Inbound inbound;
  size_t processed = 0;
  while (processed < 4 && popInbound(inbound)) {
    ++processed;
    if (!processInbound(inbound)) {
      return false;
    }
  }
  return true;
}

bool serviceHeartbeatIfDue(uint32_t tick) {
  if (static_cast<uint32_t>(tick - gLastHeartbeatMs) < APP_HEARTBEAT_INTERVAL_MS) {
    return true;
  }
  gLastHeartbeatMs = tick;
  const std::string heartbeat = app::buildHeartbeatJson(nextMessageId(), nowMs(), uptimeMs());
  return publishMessage(app::PublishChannel::Event, heartbeat);
}

void scheduleReconnect() {
  uint32_t base = gBackoffMs;
  if (base < kReconnectInitialMs) {
    base = kReconnectInitialMs;
  }
  if (base > kReconnectMaxMs) {
    base = kReconnectMaxMs;
  }
  const uint32_t jitterSpan = base / 4;
  const uint32_t jitter = jitterSpan > 0 ? (esp_random() % (jitterSpan + 1)) : 0;
  const uint32_t delayMs = base - jitter;  // 0.75..1.0 x base, never above 60 s
  gNextMqttAttemptMs = millis() + delayMs;
  gBackoffMs = base > (kReconnectMaxMs / 2) ? kReconnectMaxMs : base * 2;
  gMqttOnline = false;
  Serial.printf("[mqtt] reconnect in %lu ms (next backoff %lu ms, jitter=%lu ms)\n",
                static_cast<unsigned long>(delayMs),
                static_cast<unsigned long>(gBackoffMs), static_cast<unsigned long>(jitter));
}

void failTransport(const char* where) {
  Serial.printf("[mqtt] connection lost (%s); closing and backing off\n", where);
  closeMqttSession(false);
  scheduleReconnect();
}

void runOnlineLoop(uint32_t tick) {
  if (!drainInboundQueue()) {
    failTransport("publish while processing inbound");
    return;
  }
  // wolfMQTT reschedules its PINGREQ at the start of each WaitMessage call.
  // A 200 ms poll is far below the 30 s keepalive and lets heartbeat run on time.
  const int rc = MqttClient_WaitMessage(&gMqtt, kMqttPollTimeoutMs);
  if (rc != MQTT_CODE_SUCCESS && rc != MQTT_CODE_ERROR_TIMEOUT) {
    Serial.printf("[mqtt] WaitMessage failed rc=%d (%s)\n", rc, mqttRcText(rc));
    failTransport("mqtt wait");
    return;
  }
  if (rc == MQTT_CODE_SUCCESS) {
    if (!drainInboundQueue()) {
      failTransport("publish while processing inbound");
      return;
    }
  }
  if (!serviceHeartbeatIfDue(millis())) {
    failTransport("heartbeat publish");
  }
  (void)tick;
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(150);
  Serial.println();
  Serial.printf("SmartEnvHub Phase 2 firmware %s\n", APP_FIRMWARE_VERSION);

  initSafetyOutputs();

  if (!configurationIsValid()) {
    fatalConfigurationStop();
  }

  gTopics.reset(new app::Topics(APP_DEVICE_ID));
  gClientId = gTopics->clientId();
  gTopicCommand = gTopics->command();
  gTopicConfig = gTopics->config();
  gTopicAutomation = gTopics->automation();
  gTopicAvailability = gTopics->availability();
  gBootId = makeUuidV4();
  gHandler.reset(new app::CommandHandler(gState, []() { return nextMessageId(); }));
  gRxPayload.reserve(app::kMaxPayloadBytes);
  Serial.printf("[boot] deviceId=%s clientId=%s bootId=%s\n", APP_DEVICE_ID,
                gClientId.c_str(), gBootId.c_str());
  Serial.printf("[topics] subscribe: %s ; %s ; %s\n", gTopicCommand.c_str(),
                gTopicConfig.c_str(), gTopicAutomation.c_str());
  Serial.printf("[mqtt] broker=%s:%u MQTT 5.0 via wolfMQTT %s (WOLFMQTT_V5)\n",
                gBrokerHost.c_str(), static_cast<unsigned>(gBrokerPort),
                LIBWOLFMQTT_VERSION_STRING);

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(APP_WIFI_SSID, APP_WIFI_PASSWORD);
  Serial.printf("[wifi] connecting to SSID '%s' (credentials hidden)\n", APP_WIFI_SSID);

  gLastWifiKickMs = millis();
  gNextMqttAttemptMs = gLastWifiKickMs;
  gBackoffMs = kReconnectInitialMs;
}

void loop() {
  const uint32_t tick = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (gMqttOnline || gMqttInitialized) {
      Serial.println("[wifi] link lost; closing MQTT session");
      closeMqttSession(false);
      gMqttOnline = false;
    }
    if (gWifiWasUp) {
      gWifiWasUp = false;
      gTimeSynced = false;
      gBackoffMs = kReconnectInitialMs;
      Serial.println("[wifi] link lost; waiting for reconnection");
    }
    if (static_cast<uint32_t>(tick - gLastWifiKickMs) >= kWifiKickIntervalMs) {
      gLastWifiKickMs = tick;
      WiFi.reconnect();
    }
    delay(5);
    return;
  }

  if (!gWifiWasUp) {
    gWifiWasUp = true;
    gLastWifiKickMs = tick;
    gTimeSynced = false;
    gNextMqttAttemptMs = tick;
    Serial.printf("[wifi] connected, IP=%s\n", WiFi.localIP().toString().c_str());
    // Start (or restart after a link loss) lwIP SNTP only once Wi-Fi has an IP.
    // Both "synchronised" and a plausible wall clock are required before any
    // MQTT CONNECT: the protocol forbids online until SNTP succeeds.
    sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    configTime(0, 0, APP_SNTP_SERVER);
    Serial.printf("[sntp] sync requested from %s\n", APP_SNTP_SERVER);
  }

  if (!gTimeSynced) {
    if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED &&
        time(nullptr) >= kMinValidEpochSeconds) {
      gTimeSynced = true;
      Serial.printf("[sntp] synced: epochMs=%lld\n", static_cast<long long>(nowMs()));
    } else {
      delay(5);
      return;
    }
  }

  if (gMqttOnline) {
    runOnlineLoop(tick);
    delay(5);
    return;
  }

  if (static_cast<int32_t>(tick - gNextMqttAttemptMs) >= 0) {
    Serial.println("[mqtt] attempting connection...");
    if (startMqttAttempt()) {
      gLastWifiKickMs = millis();
    } else {
      closeMqttSession(false);
      scheduleReconnect();
    }
  }

  delay(5);
}
