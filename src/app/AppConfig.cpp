#include "app/AppConfig.h"

#include <string>

#include "app/ProvisioningConfig.hpp"

namespace app {
namespace {

std::string textOrEmpty(const char* value) {
  return value == nullptr ? std::string() : std::string(value);
}

}  // namespace

bool validateConfig(const AppConfig& config, std::string& error) {
  error.clear();
  ProvisioningConfig network;
  network.wifiSsid = textOrEmpty(config.wifi.ssid);
  network.wifiPassword = textOrEmpty(config.wifi.password);
  network.sntpServer = textOrEmpty(config.wifi.sntpServer);
  network.brokerHost = textOrEmpty(config.emqxBroker.host);
  network.brokerPort = config.emqxBroker.port;
  network.brokerUsername = textOrEmpty(config.emqxBroker.username);
  network.brokerPassword = textOrEmpty(config.emqxBroker.password);
  network.deviceId = textOrEmpty(config.device.id);
  return validateProvisioningConfig(network, error);
}

}  // namespace app
