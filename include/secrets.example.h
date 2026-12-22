#pragma once

// Copy this file to include/secrets.h (git-ignored) and replace the values.
// Do NOT commit real Wi-Fi or MQTT credentials.
// The #ifndef guards let PlatformIO environment variables take precedence.

#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID "replace-with-wifi-ssid"
#endif

#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD "replace-with-wifi-password"
#endif

// Plaintext broker URI: mqtt://HOST or mqtt://HOST:PORT (default port 1883).
// This firmware build has no TLS configuration and always speaks MQTT 5.0.
#ifndef APP_MQTT_URI
#define APP_MQTT_URI "mqtt://192.168.1.10:1883"
#endif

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
