#pragma once

// Copy this file to include/secrets.h (git-ignored) and replace the values.
// Do NOT commit real Wi-Fi or MQTT credentials.
// The #ifndef guards let PlatformIO environment variables take precedence.
// Broker host/port and pin assignments live in include/app/AppConfig.h.

#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID "replace-with-wifi-ssid"
#endif

#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD "replace-with-wifi-password"
#endif

// Broker credentials only. The broker address/port are configured separately
// in include/app/AppConfig.h (APP_MQTT_HOST / APP_MQTT_PORT). This firmware
// build has no TLS configuration and always speaks MQTT 5.0.
//
// Set both to "" if the broker allows anonymous clients (development only).
#ifndef APP_MQTT_USERNAME
#define APP_MQTT_USERNAME "device-esp32-main"
#endif

#ifndef APP_MQTT_PASSWORD
#define APP_MQTT_PASSWORD "replace-with-mqtt-password"
#endif

#ifndef APP_DEVICE_ID
#define APP_DEVICE_ID "esp32-main"
#endif

#ifndef APP_SNTP_SERVER
#define APP_SNTP_SERVER "pool.ntp.org"
#endif
