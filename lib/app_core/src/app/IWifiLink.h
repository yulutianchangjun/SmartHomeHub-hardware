#pragma once

#include <cstdint>

namespace app {

// Snapshot of one Wi-Fi/SNTP poll. `linkUp` is true only on the first poll
// after the station obtains an IP; `linkLost` only on the transition away.
struct WifiLinkEvents {
  bool connected = false;
  bool linkUp = false;
  bool linkLost = false;
  bool timeSynced = false;
};

// Port for the station Wi-Fi link and SNTP time source. App only asks this
// interface for events; it never calls Arduino WiFi directly for the normal
// connected path.
class IWifiLink {
 public:
  virtual ~IWifiLink() = default;
  virtual void begin(std::uint32_t nowMs) = 0;
  virtual WifiLinkEvents poll(std::uint32_t nowMs) = 0;
  virtual void noteHealthy(std::uint32_t nowMs) = 0;
};

}  // namespace app
