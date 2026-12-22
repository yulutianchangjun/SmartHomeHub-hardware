#pragma once

#include <cstddef>
#include <cstdint>

namespace app {

// Sensirion-style CRC-8 used by AHT20: polynomial 0x31, init 0xFF, no final
// XOR. Kept as a pure function so host tests can cover the frame checks.
std::uint8_t aht20Crc8(const std::uint8_t* data, std::size_t length);

// Decode the seven bytes returned by an AHT20 read (status + 5 data bytes +
// CRC). Rejects bad CRC, a busy status and an un-calibrated status.
bool decodeAht20Frame(const std::uint8_t frame[7], double& temperatureC,
                      double& humidityPercent);

// BMP280/BME280-style calibration coefficients as stored in registers
// 0x88..0x9F (24 bytes, little-endian). Only pressure compensation is exposed.
struct Bmp280Calibration {
  std::uint16_t digT1 = 0;
  std::int16_t digT2 = 0;
  std::int16_t digT3 = 0;
  std::uint16_t digP1 = 0;
  std::int16_t digP2 = 0;
  std::int16_t digP3 = 0;
  std::int16_t digP4 = 0;
  std::int16_t digP5 = 0;
  std::int16_t digP6 = 0;
  std::int16_t digP7 = 0;
  std::int16_t digP8 = 0;
  std::int16_t digP9 = 0;
};

bool parseBmp280Calibration(const std::uint8_t raw[24],
                            Bmp280Calibration& calibration);

// Split a six-byte burst from 0xF7 into the 20-bit ADC pressure and ADC
// temperature values. ADC temperature is used only inside the compensation
// formula; it is never emitted as an ambient temperature reading.
bool parseBmp280RawFrame(const std::uint8_t raw[6], std::int32_t& adcPressure,
                         std::int32_t& adcTemperature);

// Bosch BMP280 double-precision compensation formula. Returns pressure in hPa.
// Returns false for a degenerate calibration (division by zero or non-finite
// result) so the caller can report an invalid reading instead of guessing.
bool compensateBmp280PressureHpa(const Bmp280Calibration& calibration,
                                 std::int32_t adcTemperature,
                                 std::int32_t adcPressure,
                                 double& pressureHpa);

// GY-302/BH1750 high-resolution mode conversion (raw counts / 1.2 = lux).
double bh1750LuxFromRaw(std::uint16_t raw);

}  // namespace app
