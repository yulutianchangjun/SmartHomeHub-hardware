#include "app/SensorMath.hpp"

#include <cmath>

namespace app {
namespace {

std::uint16_t readU16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(p[0]) |
      (static_cast<std::uint16_t>(p[1]) << 8));
}

std::int16_t readS16(const std::uint8_t* p) {
  return static_cast<std::int16_t>(readU16(p));
}

}  // namespace

std::uint8_t aht20Crc8(const std::uint8_t* data, std::size_t length) {
  std::uint8_t crc = 0xFF;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80U) != 0U ? static_cast<std::uint8_t>((crc << 1) ^ 0x31U)
                                : static_cast<std::uint8_t>(crc << 1);
    }
  }
  return crc;
}

bool decodeAht20Frame(const std::uint8_t frame[7], double& temperatureC,
                      double& humidityPercent) {
  if (frame == nullptr) {
    return false;
  }
  if (aht20Crc8(frame, 6) != frame[6]) {
    return false;
  }
  // Status bit 7 is busy; bit 3 indicates that the calibration is loaded.
  if ((frame[0] & 0x80U) != 0U || (frame[0] & 0x08U) == 0U) {
    return false;
  }
  const std::uint32_t rawHumidity =
      (static_cast<std::uint32_t>(frame[1]) << 12) |
      (static_cast<std::uint32_t>(frame[2]) << 4) |
      (static_cast<std::uint32_t>(frame[3]) >> 4);
  const std::uint32_t rawTemperature =
      (static_cast<std::uint32_t>(frame[3] & 0x0FU) << 16) |
      (static_cast<std::uint32_t>(frame[4]) << 8) |
      static_cast<std::uint32_t>(frame[5]);
  const double temperature =
      static_cast<double>(rawTemperature) * 200.0 / 1048576.0 - 50.0;
  const double humidity =
      static_cast<double>(rawHumidity) * 100.0 / 1048576.0;
  if (!std::isfinite(temperature) || !std::isfinite(humidity)) {
    return false;
  }
  temperatureC = temperature;
  humidityPercent = humidity;
  return true;
}

bool parseBmp280Calibration(const std::uint8_t raw[24],
                            Bmp280Calibration& calibration) {
  if (raw == nullptr) {
    return false;
  }
  Bmp280Calibration c;
  c.digT1 = readU16(raw + 0);
  c.digT2 = readS16(raw + 2);
  c.digT3 = readS16(raw + 4);
  c.digP1 = readU16(raw + 6);
  c.digP2 = readS16(raw + 8);
  c.digP3 = readS16(raw + 10);
  c.digP4 = readS16(raw + 12);
  c.digP5 = readS16(raw + 14);
  c.digP6 = readS16(raw + 16);
  c.digP7 = readS16(raw + 18);
  c.digP8 = readS16(raw + 20);
  c.digP9 = readS16(raw + 22);
  // P1 is the pressure scaling coefficient. Zero cannot produce a usable
  // pressure and all-zero calibration flash is a common bus/read failure shape.
  if (c.digP1 == 0) {
    return false;
  }
  calibration = c;
  return true;
}

bool parseBmp280RawFrame(const std::uint8_t raw[6], std::int32_t& adcPressure,
                         std::int32_t& adcTemperature) {
  if (raw == nullptr) {
    return false;
  }
  adcPressure =
      (static_cast<std::int32_t>(raw[0]) << 12) |
      (static_cast<std::int32_t>(raw[1]) << 4) |
      (static_cast<std::int32_t>(raw[2]) >> 4);
  adcTemperature =
      (static_cast<std::int32_t>(raw[3]) << 12) |
      (static_cast<std::int32_t>(raw[4]) << 4) |
      (static_cast<std::int32_t>(raw[5]) >> 4);
  return true;
}

bool compensateBmp280PressureHpa(const Bmp280Calibration& c,
                                 std::int32_t adcTemperature,
                                 std::int32_t adcPressure,
                                 double& pressureHpa) {
  const double varT1 =
      (static_cast<double>(adcTemperature) / 16384.0 -
       static_cast<double>(c.digT1) / 1024.0) *
      static_cast<double>(c.digT2);
  const double centred =
      static_cast<double>(adcTemperature) / 131072.0 -
      static_cast<double>(c.digT1) / 8192.0;
  const double varT2 = centred * centred * static_cast<double>(c.digT3);
  const double tFine = varT1 + varT2;

  double var1 = tFine / 2.0 - 64000.0;
  double var2 = var1 * var1 * static_cast<double>(c.digP6) / 32768.0;
  var2 += var1 * static_cast<double>(c.digP5) * 2.0;
  var2 = var2 / 4.0 + static_cast<double>(c.digP4) * 65536.0;
  var1 = (static_cast<double>(c.digP3) * var1 * var1 / 524288.0 +
          static_cast<double>(c.digP2) * var1) /
         524288.0;
  var1 = (1.0 + var1 / 32768.0) * static_cast<double>(c.digP1);
  if (var1 == 0.0 || !std::isfinite(var1)) {
    return false;
  }

  double pressure = 1048576.0 - static_cast<double>(adcPressure);
  pressure = (pressure - var2 / 4096.0) * 6250.0 / var1;
  var1 = static_cast<double>(c.digP9) * pressure * pressure / 2147483648.0;
  var2 = pressure * static_cast<double>(c.digP8) / 32768.0;
  pressure = pressure + (var1 + var2 + static_cast<double>(c.digP7)) / 16.0;
  const double hPa = pressure / 100.0;
  if (!std::isfinite(hPa)) {
    return false;
  }
  pressureHpa = hPa;
  return true;
}

double bh1750LuxFromRaw(std::uint16_t raw) {
  return static_cast<double>(raw) / 1.2;
}

}  // namespace app
