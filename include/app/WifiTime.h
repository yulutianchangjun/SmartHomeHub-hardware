#pragma once

#include <cstdint>

#include "app/AppConfig.h"
#include "app/IWifiLink.h"

namespace app {

// Owns the Wi-Fi link and the SNTP clock check. The transport must not attempt
// an MQTT connection until poll() reports both connected and timeSynced.
class WifiTime final : public IWifiLink {
 public:
  WifiTime(const WifiConfig& config, std::uint32_t kickIntervalMs);

  void begin(std::uint32_t nowMs) override;
  WifiLinkEvents poll(std::uint32_t nowMs) override;

  // A successful MQTT attempt delays the next Wi-Fi reconnect kick.
  void noteHealthy(std::uint32_t nowMs) override;

 private:
  const WifiConfig& config_;
  std::uint32_t kickIntervalMs_;
  std::uint32_t lastKickMs_ = 0;
  bool wifiWasUp_ = false;
  bool timeSynced_ = false;
};

}  // namespace app
