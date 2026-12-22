#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// Explicit project include (before WiFi.h) so PlatformIO's LDF sees and links
// the Arduino-ESP32 Networking library; WiFiGeneric.h needs its include path.
#include <Network.h>
#include <WiFi.h>
#include <wolfmqtt/mqtt_client.h>

#include "app/AppConfig.h"
#include "app/IMqttTransport.h"

namespace app {

// Owns every wolfMQTT object and the TCP socket. It performs the MQTT 5.0
// CONNECT (QoS1 will, clean start), QoS1 publish, QoS1 subscribe and inbound
// reassembly. It never touches the fan or the device state: received complete
// PUBLISH packets are queued here and handed to App for protocol handling.
// wolfMQTT is synchronous and runs only in the Arduino loop task.
class MqttTransport final : public IMqttTransport {
 public:
  MqttTransport(const EmqxBrokerConfig& config, const MqttTuning& tuning);

  // Initialize a fresh client, connect TCP and complete MQTT 5.0 CONNECT.
  bool connect(const std::string& clientId, const std::string& willTopic,
               const std::string& willPayload) override;

  // Tear down the current client/socket (optionally sending DISCONNECT).
  void close(bool graceful) override;

  bool isInitialized() const override { return initialized_; }
  bool isConnected() const override { return connected_; }

  bool publish(const std::string& topic, const std::string& payload,
               bool retain) override;
  bool subscribe(const std::vector<std::string>& filters) override;

  // One non-blocking-ish poll for an inbound packet. On kError the caller
  // should tear down the session and schedule a reconnect.
  PollResult poll(int timeoutMs) override;

  // Pop a complete inbound PUBLISH that was queued by the message callback.
  bool popInbound(Inbound& out) override;

 private:
  static int networkConnect(void* context, const char* host, word16 port,
                            int timeout_ms);
  static int networkRead(void* context, byte* buf, int buf_len,
                         int timeout_ms);
  static int networkWrite(void* context, const byte* buf, int buf_len,
                          int timeout_ms);
  static int networkDisconnect(void* context);
  static int messageCallback(MqttClient* client, MqttMessage* message,
                             byte msg_new, byte msg_done);

  bool initialize();
  int handleMessage(MqttMessage* message, byte msg_new, byte msg_done);
  bool gotCompleteMessage();
  void resetRxAssembly();
  void enqueueInbound(Inbound&& message);
  uint16_t nextPacketId();

  const EmqxBrokerConfig& config_;
  const MqttTuning& tuning_;

  WiFiClient net_;
  MqttClient mqtt_{};
  MqttNet mqttNet_{};
  alignas(8) byte txBuf_[kMqttBufferBytes]{};
  alignas(8) byte rxBuf_[kMqttBufferBytes]{};
  bool initialized_ = false;
  bool connected_ = false;
  uint16_t nextPacketId_ = 0;

  // Only touched while MqttClient_WaitMessage / publish waits decode a packet.
  bool rxActive_ = false;
  bool rxTooLarge_ = false;
  std::string rxTopic_;
  std::string rxPayload_;
  uint32_t rxExpected_ = 0;
  uint32_t rxReceived_ = 0;
  uint32_t lastInboundAtMs_ = 0;

  // Complete PUBLISH packets survive a reconnect because they were already
  // acknowledged to the broker at the MQTT layer.
  std::deque<Inbound> inbound_;
};

}  // namespace app
