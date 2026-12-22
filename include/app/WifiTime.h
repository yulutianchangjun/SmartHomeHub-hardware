#pragma once

#include <cstdint>

#include "app/AppConfig.h"

namespace app {

// Owns the Wi-Fi link and the SNTP clock check. The transport must not attempt
// an MQTT connection until poll() reports both connected and timeSynced.
class WifiTime {
 public:
  struct Events {
    bool connected = false;
    bool linkUp = false;
    bool linkLost = false;
    bool timeSynced = false;
  };

  WifiTime(const WifiConfig& config, std::uint32_t kickIntervalMs);

  void begin(std::uint32_t nowMs);
  Events poll(std::uint32_t nowMs);

  // A successful MQTT attempt delays the next Wi-Fi reconnect kick.
  void noteHealthy(std::uint32_t nowMs);

 private:
  const WifiConfig& config_;
  std::uint32_t kickIntervalMs_;
  std::uint32_t lastKickMs_ = 0;
  bool wifiWasUp_ = false;
  bool timeSynced_ = false;
};

}  // namespace app
