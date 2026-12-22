// SmartHomeHub firmware entry point (Phases 2-4 + local Phase 7 provisioning).
//
// All behavior lives in src/app/ classes (declared in include/app/):
//   App           top-level lifecycle (begin/loop) and protocol orchestration
//   WifiTime      Wi-Fi link + SNTP sync gate
//   MqttTransport wolfMQTT MQTT 5.0 session/publish/subscribe/receive
//   FanControl    safety-low GPIO setup and GPIO26 fan output
//   AppConfig     centralized typed compile-time defaults (pins, broker, tuning)
//   SensorHub     I2C sensors and LD2410C OUT presence input
//   ConfigStore   NVS persistence for runtime config
// setup() and loop() intentionally contain only these two entry calls.

#include <Arduino.h>

#include "app/App.h"

void setup() { app::App::instance().begin(); }

void loop() { app::App::instance().loop(); }
