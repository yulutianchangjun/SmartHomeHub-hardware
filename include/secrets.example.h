#pragma once

// OPTIONAL build-time seed only. Normal setup is runtime provisioning from the
// ESP32's local SoftAP portal (or serial `provision`) into NVS; you do not need
// this file for that path. Copy it to include/secrets.h (git-ignored) only if
// you deliberately want a seeded firmware when no NVS record exists. Do NOT
// commit real Wi-Fi or MQTT credentials. The placeholder values below are not
// usable as-is; an empty APP_MQTT_HOST keeps first boot in the setup portal.
// The #ifndef guards let PlatformIO environment variables take precedence.
// All fields are EMQX MQTT broker settings, never a Spring Boot HTTP endpoint.

#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID "replace-with-wifi-ssid"
#endif

#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD "replace-with-wifi-password"
#endif

// EMQX MQTT broker hostname or IPv4, without scheme/port/path. The equivalent
// compile-time defaults live in include/app/AppConfig.h; runtime NVS settings
// always win. This firmware has no TLS configuration and always speaks MQTT 5.0.
#ifndef APP_MQTT_HOST
#define APP_MQTT_HOST ""
#endif

#ifndef APP_MQTT_PORT
#define APP_MQTT_PORT 1883
#endif

// EMQX broker credentials only. Leave both empty only when that broker allows
// anonymous clients (development only). They are not backend login credentials.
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
