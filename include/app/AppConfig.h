#pragma once

// Centralized, typed COMPILE-TIME DEFAULTS for the SmartHomeHub terminal.
//
// NETWORK TOPOLOGY: this firmware is an MQTT 5.0 client of an EMQX MQTT
// broker. It does NOT call the Spring Boot backend's HTTP API. The device and
// the backend exchange business messages only through EMQX topics.
//
// Normal network setup is local and runtime: Wi-Fi, EMQX broker host/port/
// username/password, deviceId and SNTP are entered in the SoftAP captive
// portal and persisted in NVS. See README.md ("本地配网"). Serial commands
// `provision` / `clear` re-open the portal or wipe the stored record.
//
// Runtime NVS provisioning record > the build-time values below.
// Build-time defaults themselves follow this order (highest first):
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
// Front-panel buttons from the schematic ("功能按键模块"), all active-low:
// B1=GPIO32 confirm, B2=GPIO33 select, B3=GPIO12 menu. B3 is a strapping pin
// and is only ever configured as INPUT_PULLUP, never driven as an output.
#ifndef APP_PANEL_B1_GPIO
#define APP_PANEL_B1_GPIO 32
#endif
#ifndef APP_PANEL_B2_GPIO
#define APP_PANEL_B2_GPIO 33
#endif
#ifndef APP_PANEL_B3_GPIO
#define APP_PANEL_B3_GPIO 12
#endif
// Single WS2812B-B "氛围灯" on the schematic (D23 -> SN74AHCT125D -> DIN).
#ifndef APP_WS2812_GPIO
#define APP_WS2812_GPIO 23
#endif
#ifndef APP_OLED_I2C_ADDRESS
#define APP_OLED_I2C_ADDRESS 0x3C
#endif

// ---------------------------------------------------------------------------
// Wi-Fi and SNTP
// ---------------------------------------------------------------------------
// Empty defaults let the firmware compile without credentials. With no NVS
// provisioning record and an empty SSID it enters the non-blocking local
// setup portal instead of guessing.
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
// EMQX MQTT broker (NOT the Spring Boot HTTP backend)
// ---------------------------------------------------------------------------
// APP_MQTT_HOST is the hostname or IPv4 of the EMQX broker only. It is a bare
// host (no "mqtt://" scheme, ":port" or path); the port is APP_MQTT_PORT.
// Typical values: the LAN address of a local EMQX development container, or
// an EMQX Cloud deployment hostname. This firmware has no TLS support, so only
// a plaintext MQTT listener (typically 1883) works.
//
// The default host is intentionally empty: do not silently connect to a
// public/anonymous broker or to the backend. Provide an EMQX endpoint through
// the first-boot provisioning portal, or set the build-time default here /
// through APP_MQTT_HOST and APP_MQTT_PORT for a seeded install.
#ifndef APP_MQTT_HOST
#define APP_MQTT_HOST ""
#endif
#ifndef APP_MQTT_PORT
#define APP_MQTT_PORT 1883
#endif
// EMQX broker credentials. Leave both empty only if that broker permits
// anonymous clients (development only). Never commit real credentials.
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
#define APP_FIRMWARE_VERSION "0.4.0-p4"
#endif
#ifndef APP_HEARTBEAT_INTERVAL_MS
#define APP_HEARTBEAT_INTERVAL_MS 30000UL
#endif

namespace app
{

  struct WifiConfig
  {
    const char *ssid;
    const char *password;
    const char *sntpServer;
  };

  // Describes the EMQX MQTT broker endpoint, never a Spring Boot HTTP server.
  struct EmqxBrokerConfig
  {
    const char *host;
    std::uint16_t port;
    const char *username;
    const char *password;
  };

  struct DeviceConfig
  {
    const char *id;
    const char *firmwareVersion;
    std::uint32_t heartbeatIntervalMs;
  };

  struct HardwareConfig
  {
    int fanGpio;
    int buzzerGpio;
  };

  // Front panel peripherals: three buttons and one WS2812B. The 0.96" SSD1306
  // shares the sensor I2C bus (GPIO21/22) and is probed at 0x3C then 0x3D.
  struct PanelConfig
  {
    int confirmButtonGpio;
    int selectButtonGpio;
    int menuButtonGpio;
    int ws2812Gpio;
    std::uint8_t oledI2cAddress;
  };

  // Phase 3 sensor wiring (docs/hardware/GPIO_MAPPING.md and
  // HARDWARE_COMPONENTS.md). AHT20/BMP280/BH1750 share the I2C bus; the LD2410C
  // is sampled by its OUT pin only (GPIO27, input). Its active level is a board
  // assumption that still has to be confirmed on real hardware: set
  // presenceActiveHigh=false if this module's OUT idles high and pulls low on
  // presence. Addresses 0x38/0x23 are typical module addresses and are probed
  // again at boot; bmp280Address=0 auto-detects 0x76 then 0x77 by chip id.
  // UART2/GPIO16/17 are intentionally never configured.
  struct SensorConfig
  {
    int i2cSdaGpio;
    int i2cSclGpio;
    std::uint32_t i2cClockHz;
    std::uint8_t aht20Address;
    std::uint8_t bmp280Address;
    std::uint8_t bh1750Address;
    int presenceGpio;
    bool presenceActiveHigh;
  };

  struct MqttTuning
  {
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
  inline constexpr EmqxBrokerConfig kEmqxBrokerConfig{
      APP_MQTT_HOST, static_cast<std::uint16_t>(APP_MQTT_PORT), APP_MQTT_USERNAME,
      APP_MQTT_PASSWORD};
  inline constexpr DeviceConfig kDeviceConfig{
      APP_DEVICE_ID, APP_FIRMWARE_VERSION,
      static_cast<std::uint32_t>(APP_HEARTBEAT_INTERVAL_MS)};
  inline constexpr HardwareConfig kHardwareConfig{APP_FAN_GPIO, APP_BUZZER_GPIO};
  inline constexpr SensorConfig kSensorConfig{
      /*i2cSdaGpio=*/21, /*i2cSclGpio=*/22, /*i2cClockHz=*/100000,
      /*aht20Address=*/0x38, /*bmp280Address=*/0x00, /*bh1750Address=*/0x23,
      /*presenceGpio=*/27, /*presenceActiveHigh=*/true};
  inline constexpr PanelConfig kPanelConfig{
      APP_PANEL_B1_GPIO, APP_PANEL_B2_GPIO, APP_PANEL_B3_GPIO,
      APP_WS2812_GPIO, static_cast<std::uint8_t>(APP_OLED_I2C_ADDRESS)};
  inline constexpr MqttTuning kMqttTuning{
      /*keepaliveSeconds=*/30, /*networkTimeoutMs=*/15000,
      /*connectTimeoutMs=*/25000, /*pollTimeoutMs=*/200,
      /*reconnectInitialMs=*/1000, /*reconnectMaxMs=*/60000,
      /*wifiKickIntervalMs=*/15000, /*maxQueuedInbound=*/8};

  struct AppConfig
  {
    WifiConfig wifi;
    EmqxBrokerConfig emqxBroker;
    DeviceConfig device;
    HardwareConfig hardware;
    SensorConfig sensors;
    PanelConfig panel;
    MqttTuning mqttTuning;
  };

  inline constexpr AppConfig kAppConfig{kWifiConfig, kEmqxBrokerConfig,
                                        kDeviceConfig, kHardwareConfig,
                                        kSensorConfig, kPanelConfig,
                                        kMqttTuning};
  inline constexpr int kMqttBufferBytes = 8192;

  static_assert(kHardwareConfig.fanGpio == 26,
                "The verified fan output is GPIO26 (see docs/hardware).");
  static_assert(kHardwareConfig.buzzerGpio == 25,
                "The verified buzzer is GPIO25 (see docs/hardware).");
  static_assert(kHardwareConfig.fanGpio != 12 && kHardwareConfig.buzzerGpio != 12,
                "Fan/buzzer must not share GPIO12 with the B3 menu input.");
  static_assert(APP_MQTT_PORT >= 1 && APP_MQTT_PORT <= 65535,
                "APP_MQTT_PORT must be 1..65535.");
  static_assert(APP_HEARTBEAT_INTERVAL_MS >= 5000UL &&
                    APP_HEARTBEAT_INTERVAL_MS <= 600000UL,
                "APP_HEARTBEAT_INTERVAL_MS must be 5000..600000.");
  static_assert(kSensorConfig.i2cSdaGpio == 21 && kSensorConfig.i2cSclGpio == 22,
                "Phase 3 I2C bus is fixed to SDA=GPIO21 / SCL=GPIO22.");
  static_assert(kSensorConfig.presenceGpio == 27,
                "LD2410C OUT is sampled only on GPIO27.");
  static_assert(kSensorConfig.i2cClockHz >= 10000 &&
                    kSensorConfig.i2cClockHz <= 400000,
                "I2C clock must be 10k..400k Hz.");
  static_assert(kSensorConfig.aht20Address >= 0x08 &&
                    kSensorConfig.aht20Address <= 0x77 &&
                    kSensorConfig.bh1750Address >= 0x08 &&
                    kSensorConfig.bh1750Address <= 0x77 &&
                    (kSensorConfig.bmp280Address == 0 ||
                     kSensorConfig.bmp280Address == 0x76 ||
                     kSensorConfig.bmp280Address == 0x77),
                "Sensor I2C addresses must be valid 7-bit addresses.");
  static_assert(kPanelConfig.confirmButtonGpio == 32 &&
                    kPanelConfig.selectButtonGpio == 33 &&
                    kPanelConfig.menuButtonGpio == 12 &&
                    kPanelConfig.ws2812Gpio == 23,
                "Front-panel wiring is fixed by the schematic: B1=32 B2=33 "
                "B3=12 WS2812=23.");
  static_assert(kPanelConfig.oledI2cAddress == 0x3C ||
                    kPanelConfig.oledI2cAddress == 0x3D,
                "SSD1306 OLED address must be 0x3C or 0x3D.");
  static_assert(kPanelConfig.confirmButtonGpio != kPanelConfig.selectButtonGpio &&
                    kPanelConfig.confirmButtonGpio != kPanelConfig.menuButtonGpio &&
                    kPanelConfig.selectButtonGpio != kPanelConfig.menuButtonGpio &&
                    kPanelConfig.ws2812Gpio != kPanelConfig.confirmButtonGpio &&
                    kPanelConfig.ws2812Gpio != kPanelConfig.selectButtonGpio &&
                    kPanelConfig.ws2812Gpio != kPanelConfig.menuButtonGpio &&
                    kPanelConfig.ws2812Gpio != kHardwareConfig.fanGpio &&
                    kPanelConfig.ws2812Gpio != kHardwareConfig.buzzerGpio &&
                    kPanelConfig.menuButtonGpio != kHardwareConfig.fanGpio &&
                    kPanelConfig.menuButtonGpio != kHardwareConfig.buzzerGpio,
                "Front-panel pins must not collide with fan/buzzer or each "
                "other.");
  static_assert(kSensorConfig.presenceGpio != 12 &&
                    kSensorConfig.i2cSdaGpio != 12 &&
                    kSensorConfig.i2cSclGpio != 12 &&
                    kSensorConfig.presenceGpio != 16 &&
                    kSensorConfig.presenceGpio != 17 &&
                    kSensorConfig.i2cSdaGpio != 16 &&
                    kSensorConfig.i2cSdaGpio != 17 &&
                    kSensorConfig.i2cSclGpio != 16 &&
                    kSensorConfig.i2cSclGpio != 17,
                "Sensor pins must not use GPIO12 or UART2 GPIO16/17.");

  // Runtime validation for string settings using the same rules as local
  // provisioning. Empty/malformed values make App enter the non-blocking setup
  // portal (fan/buzzer LOW), not connect to an unknown broker.
  bool validateConfig(const AppConfig &config, std::string &error);

} // namespace app
