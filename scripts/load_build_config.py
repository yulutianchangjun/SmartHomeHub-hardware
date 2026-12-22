"""Inject optional PlatformIO build-time configuration from environment variables.

Copy include/secrets.example.h to include/secrets.h for a local header-based
setup, and/or set the APP_* environment variables listed below before `pio run`.
Nothing is written back into the repository.
"""

import os

Import("env")  # noqa: F821 - provided by PlatformIO's SCons environment

_STRING_KEYS = (
    "APP_WIFI_SSID",
    "APP_WIFI_PASSWORD",
    "APP_MQTT_URI",
    "APP_MQTT_USERNAME",
    "APP_MQTT_PASSWORD",
    "APP_DEVICE_ID",
    "APP_SNTP_SERVER",
    "APP_FIRMWARE_VERSION",
)

for key in _STRING_KEYS:
    value = os.environ.get(key)
    if value is not None:
        # StringifyMacro correctly escapes quotes/backslashes for CPPDEFINES on
        # both the Xtensa GCC toolchain and the native Windows host compiler.
        env.Append(CPPDEFINES=[(key, env.StringifyMacro(value))])

# Arduino-ESP32 3.x ships WiFi and Networking as two bundled framework
# libraries. WiFiGeneric.h includes "Network.h", but PlatformIO's LDF applies
# Networking's include path to the application, not to WiFi's own sources.
# Add the bundled include directory so WiFiGeneric.h can be compiled (the
# application includes Network.h explicitly, which also makes the LDF link the
# Networking library). Resolve the path from the installed platform so this
# works on any machine/PlatformIO home.
_platform = env.PioPlatform()
_framework_dir = _platform.get_package_dir("framework-arduinoespressif32")
if _framework_dir:
    _network_include = os.path.join(_framework_dir, "libraries", "Network", "src")
    if os.path.isdir(_network_include):
        env.Append(CPPPATH=[_network_include])
