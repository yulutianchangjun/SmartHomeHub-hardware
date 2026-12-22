#pragma once

// Centralized, typed configuration for the SmartEnvHub terminal.
//
// Everything tunable lives here (credentials in the optional secrets.h):
// pin assignments, MQTT broker host/port, Wi-Fi/SNTP endpoints, device
// identity and MQTT timings.
//
// Override order (highest priority first):
//   1. APP_* environment variables handled by scripts/load_build_config.py.
//   2. include/secrets.h (copy include/secrets.example.h; git-ignored).
//   3. The defaults below.

#if __has_include("secrets.h")
#include "secrets.h"
#endif

#include <cstddef>
#include <cstdint>
#include <string>

// ---------------------------------------------------------------------------
// Pin definitions
// ---------------------------------------------------------------------------
// Fan output: GPIO26, active HIGH (R3 gate resistor + R2 gate pull-down).
#ifndef APP_FAN_GPIO
#define APP_FAN_GPIO 26
#endif
// Active buzzer (active HIGH via S8050), no external base pull-down: drive LOW
// as early as possible at boot. Remote buzzer control is intentionally absent.
#ifndef APP_BUZZER_GPIO
#define APP_BUZZER_GPIO 25
#endif

// ---------------------------------------------------------------------------
// Wi-Fi and SNTP
// ---------------------------------------------------------------------------
// Empty defaults let the firmware compile without credentials. At boot it
// reports a configuration error and stays offline instead of guessing.
#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID ""
#endif
#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD ""
#endif
#ifndef APP_SNTP_SERVER
#define APP_SNTP_SERVER "pool.ntp.org"
#endif

// ---------------------------------------------------------------------------
// MQTT broker
// ---------------------------------------------------------------------------
// LOCAL LAN TESTING: change APP_MQTT_HOST to the IP of the machine running
// the MQTT broker. The default below is only a placeholder. DHCP can change
// the LAN address at any time, so this is the single line to edit before
// rebuilding when the broker's address changes.
//
// FUTURE PUBLIC ENDPOINT: the planned public broker IP is 43.108.33.215.
// To use it, either set the host here or override APP_MQTT_HOST=43.108.33.215
// in the build environment, then rebuild/upload. This firmware opens a
// plaintext (non-TLS) MQTT connection; the broker and any router/firewall
// port forwarding must allow that endpoint and port.
//
// APP_MQTT_HOST is a bare hostname or IPv4 address: no "mqtt://" scheme, no
// ":port", no path. The port is configured separately as APP_MQTT_PORT.
#ifndef APP_MQTT_HOST
#define APP_MQTT_HOST "192.168.1.10"  // <-- LOCAL LAN BROKER: edit this line
#endif
#ifndef APP_MQTT_PORT
#define APP_MQTT_PORT 1883
#endif
// Leave both empty if the broker allows anonymous clients (development only).
#ifndef APP_MQTT_USERNAME
#define APP_MQTT_USERNAME ""
#endif
#ifndef APP_MQTT_PASSWORD
#define APP_MQTT_PASSWORD ""
#endif

// ---------------------------------------------------------------------------
// Device identity and reporting cadence
// ---------------------------------------------------------------------------
#ifndef APP_DEVICE_ID
#define APP_DEVICE_ID "esp32-main"
#endif
#ifndef APP_FIRMWARE_VERSION
#define APP_FIRMWARE_VERSION "0.2.0-p2"
#endif
#ifndef APP_HEARTBEAT_INTERVAL_MS
#define APP_HEARTBEAT_INTERVAL_MS 30000UL
#endif

namespace app {

struct WifiConfig {
  const char* ssid;
  const char* password;
  const char* sntpServer;
};

struct MqttConfig {
  const char* host;
  std::uint16_t port;
  const char* username;
  const char* password;
};

struct DeviceConfig {
  const char* id;
  const char* firmwareVersion;
  std::uint32_t heartbeatIntervalMs;
};

struct HardwareConfig {
  int fanGpio;
  int buzzerGpio;
};

struct MqttTuning {
  std::uint16_t keepaliveSeconds;
  std::uint32_t networkTimeoutMs;
  std::uint32_t connectTimeoutMs;
  std::uint32_t pollTimeoutMs;
  std::uint32_t reconnectInitialMs;
  std::uint32_t reconnectMaxMs;
  std::uint32_t wifiKickIntervalMs;
  std::size_t maxQueuedInbound;
};

inline constexpr WifiConfig kWifiConfig{APP_WIFI_SSID, APP_WIFI_PASSWORD,
                                        APP_SNTP_SERVER};
inline constexpr MqttConfig kMqttConfig{
    APP_MQTT_HOST, static_cast<std::uint16_t>(APP_MQTT_PORT), APP_MQTT_USERNAME,
    APP_MQTT_PASSWORD};
inline constexpr DeviceConfig kDeviceConfig{
    APP_DEVICE_ID, APP_FIRMWARE_VERSION,
    static_cast<std::uint32_t>(APP_HEARTBEAT_INTERVAL_MS)};
inline constexpr HardwareConfig kHardwareConfig{APP_FAN_GPIO, APP_BUZZER_GPIO};
inline constexpr MqttTuning kMqttTuning{
    /*keepaliveSeconds=*/30, /*networkTimeoutMs=*/15000,
    /*connectTimeoutMs=*/25000, /*pollTimeoutMs=*/200,
    /*reconnectInitialMs=*/1000, /*reconnectMaxMs=*/60000,
    /*wifiKickIntervalMs=*/15000, /*maxQueuedInbound=*/8};

struct AppConfig {
  WifiConfig wifi;
  MqttConfig mqtt;
  DeviceConfig device;
  HardwareConfig hardware;
  MqttTuning mqttTuning;
};

inline constexpr AppConfig kAppConfig{kWifiConfig, kMqttConfig, kDeviceConfig,
                                      kHardwareConfig, kMqttTuning};
inline constexpr int kMqttBufferBytes = 8192;

static_assert(kHardwareConfig.fanGpio == 26,
              "The verified fan output is GPIO26 (see docs/hardware).");
static_assert(kHardwareConfig.buzzerGpio == 25,
              "The verified buzzer is GPIO25 (see docs/hardware).");
static_assert(kHardwareConfig.fanGpio != 12 && kHardwareConfig.buzzerGpio != 12,
              "GPIO12 is a strapping pin and must never be initialized.");
static_assert(APP_MQTT_PORT >= 1 && APP_MQTT_PORT <= 65535,
              "APP_MQTT_PORT must be 1..65535.");
static_assert(APP_HEARTBEAT_INTERVAL_MS >= 5000UL &&
                  APP_HEARTBEAT_INTERVAL_MS <= 600000UL,
              "APP_HEARTBEAT_INTERVAL_MS must be 5000..600000.");

// Runtime validation for string settings (empty/malformed values make the
// firmware stay safely offline). Returns true when the configuration is usable.
bool validateConfig(const AppConfig& config, std::string& error);

}  // namespace app
