#include "app/AppConfig.h"

#include <cstring>

#include "app/Protocol.hpp"

namespace app {
namespace {

bool hostHasInvalidCharacters(const char* host) {
  for (const char* p = host; *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c <= 0x20 || c == 0x7F || c == '/' || c == '\\' || c == '@' ||
        c == '?' || c == '#' || c == ':') {
      return true;
    }
  }
  return false;
}

}  // namespace

bool validateConfig(const AppConfig& config, std::string& error) {
  error.clear();

  if (config.wifi.ssid == nullptr || config.wifi.ssid[0] == '\0') {
    error = "APP_WIFI_SSID is empty";
    return false;
  }
  if (config.wifi.sntpServer == nullptr || config.wifi.sntpServer[0] == '\0') {
    error = "APP_SNTP_SERVER is empty";
    return false;
  }
  if (config.mqtt.host == nullptr || config.mqtt.host[0] == '\0') {
    error = "APP_MQTT_HOST is empty";
    return false;
  }
  if (std::strlen(config.mqtt.host) > 253 ||
      hostHasInvalidCharacters(config.mqtt.host)) {
    error =
        "APP_MQTT_HOST must be a hostname or IPv4 address without scheme, "
        "port or path";
    return false;
  }
  if (config.mqtt.port == 0) {
    error = "APP_MQTT_PORT must be 1..65535";
    return false;
  }
  if (config.device.id == nullptr || !isValidDeviceId(config.device.id)) {
    error = std::string("invalid APP_DEVICE_ID '") +
            (config.device.id == nullptr ? "" : config.device.id) + "'";
    return false;
  }
  return true;
}

}  // namespace app
