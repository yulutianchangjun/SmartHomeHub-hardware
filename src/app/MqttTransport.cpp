#include <Arduino.h>

#include "app/MqttTransport.h"

#ifndef WOLFMQTT_V5
#error "This firmware requires wolfMQTT with WOLFMQTT_V5 enabled (MQTT 5.0)."
#endif

#include <cstring>

#include "app/Protocol.hpp"

namespace app {
namespace {

const char* mqttRcText(int rc) { return MqttClient_ReturnCodeToString(rc); }

}  // namespace

MqttTransport::MqttTransport(const EmqxBrokerConfig& config,
                             const MqttTuning& tuning)
    : config_(config), tuning_(tuning) {
  rxPayload_.reserve(app::kMaxPayloadBytes);
}

uint16_t MqttTransport::nextPacketId() {
  ++nextPacketId_;
  if (nextPacketId_ == 0) {
    nextPacketId_ = 1;
  }
  return nextPacketId_;
}

void MqttTransport::resetRxAssembly() {
  rxActive_ = false;
  rxTooLarge_ = false;
  rxExpected_ = 0;
  rxReceived_ = 0;
  rxTopic_.clear();
  rxPayload_.clear();
}

void MqttTransport::enqueueInbound(Inbound&& message) {
  if (inbound_.size() >= tuning_.maxQueuedInbound) {
    Serial.println("[rx] inbound queue full, dropping oldest message");
    if (!inbound_.empty()) {
      inbound_.pop_front();
    }
  }
  inbound_.push_back(std::move(message));
}

// ---- wolfMQTT transport callbacks ------------------------------------------

int MqttTransport::networkConnect(void* context, const char* host, word16 port,
                                  int timeout_ms) {
  MqttTransport* self = static_cast<MqttTransport*>(context);
  if (self == nullptr) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  self->net_.stop();
  const int connected =
      self->net_.connect(host, static_cast<uint16_t>(port), timeout_ms);
  if (connected <= 0) {
    self->net_.stop();
    return MQTT_CODE_ERROR_NETWORK;
  }
  self->net_.setTimeout(static_cast<uint32_t>(self->tuning_.networkTimeoutMs));
  return MQTT_CODE_SUCCESS;
}

int MqttTransport::networkRead(void* context, byte* buf, int buf_len,
                               int timeout_ms) {
  MqttTransport* self = static_cast<MqttTransport*>(context);
  if (self == nullptr || buf == nullptr || buf_len <= 0) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  const uint32_t started = millis();
  const uint32_t waitMs =
      timeout_ms > 0 ? static_cast<uint32_t>(timeout_ms) : 0;
  for (;;) {
    const int available = self->net_.available();
    if (available > 0) {
      const int wanted = buf_len < available ? buf_len : available;
      const int got =
          self->net_.read(buf, static_cast<size_t>(wanted));
      if (got > 0) {
        return got;
      }
    }
    if (WiFi.status() != WL_CONNECTED || !self->net_.connected()) {
      return MQTT_CODE_ERROR_NETWORK;
    }
    if (static_cast<uint32_t>(millis() - started) >= waitMs) {
      return MQTT_CODE_ERROR_TIMEOUT;
    }
    delay(1);
  }
}

int MqttTransport::networkWrite(void* context, const byte* buf, int buf_len,
                                int /*timeout_ms*/) {
  MqttTransport* self = static_cast<MqttTransport*>(context);
  if (self == nullptr || buf == nullptr || buf_len <= 0) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  const int wrote =
      static_cast<int>(self->net_.write(buf, static_cast<size_t>(buf_len)));
  if (wrote <= 0) {
    return self->net_.connected() ? MQTT_CODE_ERROR_TIMEOUT
                                  : MQTT_CODE_ERROR_NETWORK;
  }
  return wrote;
}

int MqttTransport::networkDisconnect(void* context) {
  MqttTransport* self = static_cast<MqttTransport*>(context);
  if (self == nullptr) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  self->net_.stop();
  return MQTT_CODE_SUCCESS;
}

// wolfMQTT invokes this for inbound PUBLISH packets only. It is called once
// per chunk when the payload is larger than the RX buffer; a successful return
// lets the library send the MQTT QoS1 PUBACK. All application work happens
// outside this callback via inbound_.
int MqttTransport::messageCallback(MqttClient* client, MqttMessage* message,
                                   byte msg_new, byte msg_done) {
  if (client == nullptr || client->ctx == nullptr) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }
  MqttTransport* self = static_cast<MqttTransport*>(client->ctx);
  return self->handleMessage(message, msg_new, msg_done);
}

int MqttTransport::handleMessage(MqttMessage* message, byte msg_new,
                                 byte msg_done) {
  // Any inbound application data refreshes the liveness marker, even if the
  // topic is unknown, the payload is malformed, or it is ultimately ignored.
  lastInboundAtMs_ = millis();
  if (message == nullptr) {
    return MQTT_CODE_ERROR_BAD_ARG;
  }

  if (msg_new) {
    rxTopic_.assign(message->topic_name != nullptr ? message->topic_name : "",
                    static_cast<size_t>(message->topic_name_len));
    rxPayload_.clear();
    rxExpected_ = message->total_len;
    rxReceived_ = 0;
    rxTooLarge_ =
        message->total_len > static_cast<word32>(app::kMaxPayloadBytes);
    rxActive_ = true;
  }
  if (!rxActive_) {
    return MQTT_CODE_SUCCESS;
  }
  if (message->total_len != rxExpected_ ||
      message->buffer_pos != rxReceived_) {
    Serial.println(
        "[rx] unexpected wolfMQTT fragment sequence; dropping message");
    rxActive_ = false;
    return MQTT_CODE_SUCCESS;
  }
  if (message->buffer != nullptr && message->buffer_len > 0 && !rxTooLarge_) {
    rxPayload_.append(reinterpret_cast<const char*>(message->buffer),
                      static_cast<size_t>(message->buffer_len));
  }
  rxReceived_ += message->buffer_len;

  if (msg_done || rxReceived_ >= rxExpected_) {
    if (gotCompleteMessage()) {
      enqueueInbound(Inbound{rxTopic_, rxPayload_});
    }
    rxActive_ = false;
  }
  return MQTT_CODE_SUCCESS;
}

// Kept separate so the completion condition is evaluated in one place.
bool MqttTransport::gotCompleteMessage() {
  if (rxTooLarge_) {
    Serial.printf("[rx] dropped oversized payload (%lu bytes, limit %u) on %s\n",
                  static_cast<unsigned long>(rxExpected_),
                  static_cast<unsigned>(app::kMaxPayloadBytes),
                  rxTopic_.c_str());
    return false;
  }
  if (rxReceived_ != rxExpected_ || rxTopic_.empty()) {
    Serial.printf("[rx] dropped incomplete payload (%lu/%lu bytes)\n",
                  static_cast<unsigned long>(rxReceived_),
                  static_cast<unsigned long>(rxExpected_));
    return false;
  }
  Serial.printf("[rx] received %s (%lu bytes, lastInboundAtMs=%lu)\n",
                rxTopic_.c_str(), static_cast<unsigned long>(rxExpected_),
                static_cast<unsigned long>(lastInboundAtMs_));
  return true;
}

bool MqttTransport::popInbound(Inbound& out) {
  if (inbound_.empty()) {
    return false;
  }
  out = std::move(inbound_.front());
  inbound_.pop_front();
  return true;
}

// ---- Client lifecycle -------------------------------------------------------

bool MqttTransport::initialize() {
  std::memset(&mqtt_, 0, sizeof(mqtt_));
  std::memset(&mqttNet_, 0, sizeof(mqttNet_));
  mqttNet_.context = this;
  mqttNet_.connect = &MqttTransport::networkConnect;
  mqttNet_.read = &MqttTransport::networkRead;
  mqttNet_.write = &MqttTransport::networkWrite;
  mqttNet_.disconnect = &MqttTransport::networkDisconnect;
  resetRxAssembly();

  const int rc = MqttClient_Init(
      &mqtt_, &mqttNet_, &MqttTransport::messageCallback, txBuf_,
      static_cast<int>(sizeof(txBuf_)), rxBuf_,
      static_cast<int>(sizeof(rxBuf_)),
      static_cast<int>(tuning_.networkTimeoutMs));
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] MqttClient_Init failed rc=%d (%s)\n", rc,
                  mqttRcText(rc));
    return false;
  }
  // MqttClient_Init clears the struct, so install our callback context after it.
  mqtt_.ctx = this;
  initialized_ = true;
  return true;
}

void MqttTransport::close(bool graceful) {
  if (initialized_) {
    if (graceful && connected_) {
      const int rc = MqttClient_Disconnect(&mqtt_);
      if (rc != MQTT_CODE_SUCCESS) {
        Serial.printf("[mqtt] DISCONNECT send failed rc=%d (%s)\n", rc,
                      mqttRcText(rc));
      }
    }
    MqttClient_NetDisconnect(&mqtt_);
    MqttClient_DeInit(&mqtt_);
    initialized_ = false;
  }
  net_.stop();
  connected_ = false;
  resetRxAssembly();
  // inbound_ deliberately survives reconnects: those MQTT packets were already
  // acknowledged at the protocol layer, so dropping them would lose commands.
}

bool MqttTransport::connect(const std::string& clientId,
                            const std::string& willTopic,
                            const std::string& willPayload) {
  if (!initialize()) {
    return false;
  }

  int rc = MqttClient_NetConnect(
      &mqtt_, config_.host, config_.port,
      static_cast<int>(tuning_.connectTimeoutMs), 0, nullptr);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] TCP connect to %s:%u failed rc=%d (%s)\n",
                  config_.host, static_cast<unsigned>(config_.port), rc,
                  mqttRcText(rc));
    return false;
  }
  Serial.printf("[mqtt] TCP connected %s:%u\n", config_.host,
                static_cast<unsigned>(config_.port));

  MqttConnect connect{};
  connect.keep_alive_sec = tuning_.keepaliveSeconds;
  connect.clean_session = 1;
  connect.client_id = clientId.c_str();
  connect.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;  // MQTT 5.0, never 3.1.1
  connect.username = config_.username[0] != '\0' ? config_.username : nullptr;
  connect.password = config_.password[0] != '\0' ? config_.password : nullptr;

  MqttProp* sessionExpiry = MqttClient_PropsAdd(&connect.props);
  if (sessionExpiry == nullptr) {
    Serial.println(
        "[mqtt] failed to allocate Session Expiry Interval property");
    return false;
  }
  sessionExpiry->type = MQTT_PROP_SESSION_EXPIRY_INTERVAL;
  sessionExpiry->data_int = 0;

  MqttMessage will{};
  will.qos = MQTT_QOS_1;
  will.retain = 1;
  will.topic_name = willTopic.c_str();
  will.buffer = reinterpret_cast<byte*>(const_cast<char*>(willPayload.data()));
  will.total_len = static_cast<word32>(willPayload.size());
  will.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;
  connect.enable_lwt = 1;
  connect.lwt_msg = &will;

  rc = MqttClient_Connect(&mqtt_, &connect);
  const byte connAckCode = connect.ack.return_code;
  const byte connAckFlags = connect.ack.flags;
  if (connect.props != nullptr) {
    MqttClient_PropsFree(connect.props);
    connect.props = nullptr;
  }
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] CONNECT failed rc=%d (%s) connack=0x%02x\n", rc,
                  mqttRcText(rc), static_cast<unsigned>(connAckCode));
    return false;
  }

  const int negotiatedProtocol = MqttClient_GetProtocolVersion(&mqtt_);
  if (negotiatedProtocol != MQTT_CONNECT_PROTOCOL_LEVEL_5) {
    Serial.printf(
        "[mqtt] broker negotiated MQTT protocol level %d, refusing (need 5)\n",
        negotiatedProtocol);
    return false;
  }
  if ((connAckFlags & MQTT_CONNECT_ACK_FLAG_SESSION_PRESENT) != 0) {
    Serial.println(
        "[mqtt] CONNACK illegally reported a resumed session with Clean Start=1");
    return false;
  }

  connected_ = true;
  Serial.printf(
      "[mqtt] CONNECTED protocol=5.0 clean_start=1 session_expiry=0 "
      "keepalive=%ds clientId=%s\n",
      static_cast<int>(tuning_.keepaliveSeconds), clientId.c_str());
  return true;
}

// ---- Protocol publishing -----------------------------------------------------

bool MqttTransport::publish(const std::string& topic,
                            const std::string& payload, bool retain) {
  if (!connected_) {
    Serial.println("[mqtt] publish skipped: not connected");
    return false;
  }
  if (payload.size() >
      static_cast<size_t>(kMqttBufferBytes - 1024)) {
    Serial.printf("[mqtt] publish refused: payload too large (%u bytes)\n",
                  static_cast<unsigned>(payload.size()));
    return false;
  }

  MqttPublish publish{};
  publish.qos = MQTT_QOS_1;
  publish.retain = retain ? 1 : 0;
  publish.duplicate = 0;
  publish.packet_id = nextPacketId();
  publish.topic_name = topic.c_str();
  publish.buffer = reinterpret_cast<byte*>(const_cast<char*>(payload.data()));
  publish.total_len = static_cast<word32>(payload.size());
  publish.protocol_level = MQTT_CONNECT_PROTOCOL_LEVEL_5;

  const int rc = MqttClient_Publish(&mqtt_, &publish);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] publish failed rc=%d (%s) channel=%s bytes=%u\n", rc,
                  mqttRcText(rc), topic.c_str(),
                  static_cast<unsigned>(payload.size()));
    return false;
  }
  Serial.printf("[mqtt] published qos1 retain=%d packet_id=%u %s (%u bytes)\n",
                static_cast<int>(publish.retain),
                static_cast<unsigned>(publish.packet_id), topic.c_str(),
                static_cast<unsigned>(payload.size()));
  return true;
}

bool MqttTransport::subscribe(const std::vector<std::string>& filters) {
  if (filters.empty()) {
    return true;
  }
  std::vector<MqttTopic> subscriptions(filters.size());
  for (std::size_t i = 0; i < filters.size(); ++i) {
    subscriptions[i].topic_filter = filters[i].c_str();
    subscriptions[i].qos = MQTT_QOS_1;
  }

  MqttSubscribe subscribe{};
  subscribe.packet_id = nextPacketId();
  subscribe.topic_count = static_cast<word16>(subscriptions.size());
  subscribe.topics = subscriptions.data();
  const int rc = MqttClient_Subscribe(&mqtt_, &subscribe);
  if (rc != MQTT_CODE_SUCCESS) {
    Serial.printf("[mqtt] SUBSCRIBE failed rc=%d (%s)\n", rc, mqttRcText(rc));
    return false;
  }
  for (int i = 0; i < static_cast<int>(subscribe.topic_count); ++i) {
    if (subscriptions[i].return_code !=
        MQTT_SUBSCRIBE_ACK_CODE_SUCCESS_MAX_QOS1) {
      Serial.printf(
          "[mqtt] subscription rejected or not granted QoS1: %s "
          "return_code=0x%02x\n",
          subscriptions[i].topic_filter,
          static_cast<unsigned>(subscriptions[i].return_code));
      return false;
    }
    Serial.printf("[mqtt] subscribed qos1 %s\n", subscriptions[i].topic_filter);
  }
  return true;
}

MqttTransport::PollResult MqttTransport::poll(int timeoutMs) {
  // wolfMQTT reschedules its PINGREQ at the start of each WaitMessage call.
  const int rc = MqttClient_WaitMessage(&mqtt_, timeoutMs);
  if (rc == MQTT_CODE_SUCCESS) {
    return PollResult::kMessage;
  }
  if (rc == MQTT_CODE_ERROR_TIMEOUT) {
    return PollResult::kTimeout;
  }
  Serial.printf("[mqtt] WaitMessage failed rc=%d (%s)\n", rc, mqttRcText(rc));
  return PollResult::kError;
}

}  // namespace app
