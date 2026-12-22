#include "app/WifiTime.h"

#include <Arduino.h>
#include <Network.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <sys/time.h>

#include <ctime>

#include "app/Protocol.hpp"

namespace app {
namespace {

int64_t epochNowMs() {
  struct timeval tv {};
  gettimeofday(&tv, nullptr);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

}  // namespace

WifiTime::WifiTime(const WifiConfig& config, std::uint32_t kickIntervalMs)
    : config_(config), kickIntervalMs_(kickIntervalMs) {}

void WifiTime::begin(std::uint32_t nowMs) {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(config_.ssid, config_.password);
  Serial.printf("[wifi] connecting to SSID '%s' (credentials hidden)\n",
                config_.ssid);
  lastKickMs_ = nowMs;
  wifiWasUp_ = false;
  timeSynced_ = false;
}

WifiLinkEvents WifiTime::poll(std::uint32_t nowMs) {
  WifiLinkEvents events;

  if (WiFi.status() != WL_CONNECTED) {
    if (wifiWasUp_) {
      wifiWasUp_ = false;
      timeSynced_ = false;
      events.linkLost = true;
      Serial.println("[wifi] link lost; waiting for reconnection");
    }
    if (static_cast<uint32_t>(nowMs - lastKickMs_) >= kickIntervalMs_) {
      lastKickMs_ = nowMs;
      WiFi.reconnect();
    }
    return events;
  }

  events.connected = true;
  if (!wifiWasUp_) {
    wifiWasUp_ = true;
    lastKickMs_ = nowMs;
    timeSynced_ = false;
    events.linkUp = true;
    Serial.printf("[wifi] connected, IP=%s\n",
                  WiFi.localIP().toString().c_str());
    // Start (or restart after a link loss) lwIP SNTP only once Wi-Fi has an IP.
    // Both "synchronised" and a plausible wall clock are required before any
    // MQTT CONNECT: the protocol forbids online until SNTP succeeds.
    sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    configTime(0, 0, config_.sntpServer);
    Serial.printf("[sntp] sync requested from %s\n", config_.sntpServer);
  }

  if (!timeSynced_) {
    constexpr time_t kMinValidEpochSeconds =
        static_cast<time_t>(app::kMinEpochMs / 1000);
    if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED &&
        time(nullptr) >= kMinValidEpochSeconds) {
      timeSynced_ = true;
      Serial.printf("[sntp] synced: epochMs=%lld\n",
                    static_cast<long long>(epochNowMs()));
    }
  }
  events.timeSynced = timeSynced_;
  return events;
}

void WifiTime::noteHealthy(std::uint32_t nowMs) { lastKickMs_ = nowMs; }

}  // namespace app
