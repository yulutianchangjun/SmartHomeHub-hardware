#pragma once

// Optional, git-ignored local secrets file (see secrets.example.h).
#if __has_include("secrets.h")
#include "secrets.h"
#endif

// Empty defaults allow a clean compile without credentials; the firmware logs
// a configuration error and stays offline instead of guessing credentials.
#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID ""
#endif
#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD ""
#endif
#ifndef APP_MQTT_URI
#define APP_MQTT_URI ""
#endif
#ifndef APP_MQTT_USERNAME
#define APP_MQTT_USERNAME ""
#endif
#ifndef APP_MQTT_PASSWORD
#define APP_MQTT_PASSWORD ""
#endif
#ifndef APP_DEVICE_ID
#define APP_DEVICE_ID "esp32-main"
#endif
#ifndef APP_SNTP_SERVER
#define APP_SNTP_SERVER "pool.ntp.org"
#endif
#ifndef APP_FIRMWARE_VERSION
#define APP_FIRMWARE_VERSION "0.2.0-p2"
#endif

#ifndef APP_HEARTBEAT_INTERVAL_MS
#define APP_HEARTBEAT_INTERVAL_MS 30000UL
#endif

// Fan output: GPIO26, active HIGH (R3 gate resistor + R2 gate pull-down).
#ifndef APP_FAN_GPIO
#define APP_FAN_GPIO 26
#endif
// Active buzzer (active HIGH via S8050), no external base pull-down: drive LOW
// as early as possible at boot. Remote buzzer control is intentionally absent.
#ifndef APP_BUZZER_GPIO
#define APP_BUZZER_GPIO 25
#endif
