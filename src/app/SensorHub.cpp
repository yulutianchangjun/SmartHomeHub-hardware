#include "app/SensorHub.h"

#include <Arduino.h>
#include <Wire.h>

namespace app {
namespace {

bool waitReached(uint32_t nowMs, uint32_t targetMs) {
  return static_cast<int32_t>(nowMs - targetMs) >= 0;
}

}  // namespace

void SensorHub::begin(const SensorConfig& config) {
  config_ = config;
  ahtReady_ = false;
  bhReady_ = false;
  bmpReady_ = false;
  bmpAddress_ = 0;
  pending_ = false;
  snapshot_ = makeInvalidSnapshot();

  // Shared Phase 3 I2C bus. Only the pins from SensorConfig are touched;
  // UART2/GPIO16/17 and the strapping pin GPIO12 are never configured.
  Wire.begin(config_.i2cSdaGpio, config_.i2cSclGpio, config_.i2cClockHz);
  Wire.setTimeOut(50);
  busReady_ = true;
  Serial.printf("[i2c] bus SDA=GPIO%d SCL=GPIO%d clock=%lu Hz; scanning 0x08..0x77\n",
                config_.i2cSdaGpio, config_.i2cSclGpio,
                static_cast<unsigned long>(config_.i2cClockHz));
  for (uint8_t address = 0x08; address <= 0x77; ++address) {
    if (probe(address)) {
      Serial.printf("[i2c] found address 0x%02X\n", address);
    }
  }

  if (config_.presenceGpio >= 0) {
    pinMode(config_.presenceGpio, INPUT);
    Serial.printf(
        "[sensors] presence input GPIO%d only (no UART); active level %s is "
        "an unverified board assumption\n",
        config_.presenceGpio,
        config_.presenceActiveHigh ? "HIGH" : "LOW");
  }

  ahtReady_ = initAht20();
  bhReady_ = initBh1750();
  bmpReady_ = initBmp280();
  Serial.printf("[sensors] init AHT20=%s BH1750=%s BMP280=%s (addr=0x%02X)\n",
                ahtReady_ ? "ready" : "unavailable",
                bhReady_ ? "ready" : "unavailable",
                bmpReady_ ? "ready" : "unavailable", bmpAddress_);
}

bool SensorHub::probe(uint8_t address) {
  if (!busReady_) {
    return false;
  }
  Wire.beginTransmission(address);
  return Wire.endTransmission(true) == 0;
}

bool SensorHub::writeBytes(uint8_t address, const uint8_t* data, size_t length) {
  if (!busReady_ || data == nullptr || length == 0) {
    return false;
  }
  Wire.beginTransmission(address);
  Wire.write(data, length);
  return Wire.endTransmission(true) == 0;
}

bool SensorHub::writeByte(uint8_t address, uint8_t reg, uint8_t value) {
  const uint8_t bytes[2] = {reg, value};
  return writeBytes(address, bytes, sizeof(bytes));
}

bool SensorHub::readBytes(uint8_t address, uint8_t* data, size_t length) {
  if (!busReady_ || data == nullptr || length == 0) {
    return false;
  }
  const int received = static_cast<int>(
      Wire.requestFrom(static_cast<int>(address), static_cast<int>(length)));
  if (received != static_cast<int>(length)) {
    while (Wire.available() > 0) {
      (void)Wire.read();
    }
    return false;
  }
  for (size_t i = 0; i < length; ++i) {
    const int value = Wire.read();
    if (value < 0) {
      return false;
    }
    data[i] = static_cast<uint8_t>(value);
  }
  return true;
}

bool SensorHub::readRegisters(uint8_t address, uint8_t reg, uint8_t* data,
                              size_t length) {
  if (!busReady_ || data == nullptr || length == 0) {
    return false;
  }
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return false;
  }
  return readBytes(address, data, length);
}

bool SensorHub::initAht20() {
  uint8_t status = 0;
  if (!readRegisters(config_.aht20Address, 0x71, &status, 1)) {
    return false;
  }
  if ((status & 0x08U) == 0) {
    // Calibration enable command from the AHT20 datasheet.
    const uint8_t command[3] = {0xBE, 0x08, 0x00};
    if (!writeBytes(config_.aht20Address, command, sizeof(command))) {
      return false;
    }
    delay(10);
    if (!readRegisters(config_.aht20Address, 0x71, &status, 1)) {
      return false;
    }
  }
  if ((status & 0x08U) == 0 || (status & 0x80U) != 0) {
    return false;
  }
  Serial.printf("[sensors] AHT20 at 0x%02X ready (status=0x%02X)\n",
                config_.aht20Address, status);
  return true;
}

bool SensorHub::initBh1750() {
  const uint8_t powerOn = 0x01;
  if (!writeBytes(config_.bh1750Address, &powerOn, 1)) {
    return false;
  }
  delay(10);
  const uint8_t continuousHighRes = 0x10;
  if (!writeBytes(config_.bh1750Address, &continuousHighRes, 1)) {
    return false;
  }
  delay(10);
  Serial.printf("[sensors] BH1750/GY-302 at 0x%02X ready (continuous H-res)\n",
                config_.bh1750Address);
  return true;
}

bool SensorHub::initBmp280() {
  uint8_t candidates[2] = {0x76, 0x77};
  size_t candidateCount = 2;
  if (config_.bmp280Address != 0) {
    candidates[0] = config_.bmp280Address;
    candidateCount = 1;
  }

  bool found = false;
  uint8_t address = 0;
  for (size_t i = 0; i < candidateCount; ++i) {
    uint8_t chipId = 0;
    if (readRegisters(candidates[i], 0xD0, &chipId, 1) && chipId == 0x58) {
      address = candidates[i];
      found = true;
      break;
    }
  }
  if (!found) {
    Serial.printf("[sensors] BMP280 chip id 0x58 not found at 0x76/0x77\n");
    return false;
  }

  uint8_t raw[24];
  if (!readRegisters(address, 0x88, raw, sizeof(raw))) {
    return false;
  }
  Bmp280Calibration calibration{};
  if (!parseBmp280Calibration(raw, calibration)) {
    return false;
  }
  // config register: standby 1000 ms, no IIR filter; osrs_t/osrs_p x1 and
  // forced mode are written in startSample().
  if (!writeByte(address, 0xF5, 0xA0)) {
    return false;
  }
  bmpCalibration_ = calibration;
  bmpAddress_ = address;
  Serial.printf("[sensors] BMP280 at 0x%02X ready (chip id 0x58)\n", address);
  return true;
}

bool SensorHub::startSample(uint32_t nowMs) {
  if (pending_) {
    return false;
  }
  pending_ = true;
  snapshot_ =
      makeInvalidSnapshot("SENSOR_NOT_READY", "Sensor sample not completed");

  if (busReady_) {
    if (!ahtReady_) {
      ahtReady_ = initAht20();
    }
    if (!bhReady_) {
      bhReady_ = initBh1750();
    }
    if (!bmpReady_) {
      bmpReady_ = initBmp280();
    }
  }

  if (ahtReady_) {
    const uint8_t trigger[3] = {0xAC, 0x33, 0x00};
    if (!writeBytes(config_.aht20Address, trigger, sizeof(trigger))) {
      ahtReady_ = false;
      setInvalidReading(snapshot_, Metric::Temperature, "SENSOR_BUS_ERROR",
                        "AHT20 trigger failed");
      setInvalidReading(snapshot_, Metric::Humidity, "SENSOR_BUS_ERROR",
                        "AHT20 trigger failed");
    }
  } else {
    setInvalidReading(snapshot_, Metric::Temperature, "SENSOR_UNAVAILABLE",
                      "AHT20 temperature sensor unavailable");
    setInvalidReading(snapshot_, Metric::Humidity, "SENSOR_UNAVAILABLE",
                      "AHT20 humidity sensor unavailable");
  }

  if (bhReady_) {
    // BH1750 is already in continuous high-resolution mode; poll reads it.
  } else {
    setInvalidReading(snapshot_, Metric::Illuminance, "SENSOR_UNAVAILABLE",
                      "BH1750 illuminance sensor unavailable");
  }

  if (bmpReady_) {
    // Forced mode, osrs_p x1, osrs_t x1 (ADC temperature is used only for
    // pressure compensation below and is never published).
    if (!writeByte(bmpAddress_, 0xF4, 0x25)) {
      bmpReady_ = false;
      setInvalidReading(snapshot_, Metric::Pressure, "SENSOR_BUS_ERROR",
                        "BMP280 trigger failed");
    }
  } else {
    setInvalidReading(snapshot_, Metric::Pressure, "SENSOR_UNAVAILABLE",
                      "BMP280 pressure sensor unavailable");
  }

  // LD2410C OUT is treated strictly as a boolean input. Polarity is selected
  // by SensorConfig.presenceActiveHigh (default true remains unverified).
  if (config_.presenceGpio >= 0) {
    const int level = digitalRead(config_.presenceGpio);
    const bool present = config_.presenceActiveHigh ? (level == HIGH)
                                                     : (level == LOW);
    setPresenceReading(snapshot_, present);
  }

  readyAtMs_ = nowMs + 90;
  return true;
}

bool SensorHub::poll(uint32_t nowMs, SensorSnapshot& out) {
  if (!pending_ || !waitReached(nowMs, readyAtMs_)) {
    return false;
  }
  pending_ = false;

  if (ahtReady_) {
    uint8_t frame[7];
    if (!readBytes(config_.aht20Address, frame, sizeof(frame))) {
      ahtReady_ = false;
      setInvalidReading(snapshot_, Metric::Temperature, "SENSOR_BUS_ERROR",
                        "AHT20 read failed");
      setInvalidReading(snapshot_, Metric::Humidity, "SENSOR_BUS_ERROR",
                        "AHT20 read failed");
    } else {
      double temperature = 0.0;
      double humidity = 0.0;
      if (!decodeAht20Frame(frame, temperature, humidity)) {
        setInvalidReading(snapshot_, Metric::Temperature,
                          "SENSOR_INVALID_FRAME",
                          "AHT20 CRC or status check failed");
        setInvalidReading(snapshot_, Metric::Humidity, "SENSOR_INVALID_FRAME",
                          "AHT20 CRC or status check failed");
      } else {
        (void)setNumberReading(snapshot_, Metric::Temperature, temperature);
        (void)setNumberReading(snapshot_, Metric::Humidity, humidity);
      }
    }
  }

  if (bmpReady_) {
    uint8_t raw[6];
    if (!readRegisters(bmpAddress_, 0xF7, raw, sizeof(raw))) {
      bmpReady_ = false;
      setInvalidReading(snapshot_, Metric::Pressure, "SENSOR_BUS_ERROR",
                        "BMP280 read failed");
    } else {
      std::int32_t adcPressure = 0;
      std::int32_t adcTemperature = 0;
      double pressureHpa = 0.0;
      if (!parseBmp280RawFrame(raw, adcPressure, adcTemperature) ||
          !compensateBmp280PressureHpa(bmpCalibration_, adcTemperature,
                                       adcPressure, pressureHpa)) {
        setInvalidReading(snapshot_, Metric::Pressure, "SENSOR_INVALID_FRAME",
                          "BMP280 compensation failed");
      } else {
        (void)setNumberReading(snapshot_, Metric::Pressure, pressureHpa);
      }
    }
  }

  if (bhReady_) {
    uint8_t raw[2];
    if (!readBytes(config_.bh1750Address, raw, sizeof(raw))) {
      bhReady_ = false;
      setInvalidReading(snapshot_, Metric::Illuminance, "SENSOR_BUS_ERROR",
                        "BH1750 read failed");
    } else {
      const std::uint16_t counts =
          static_cast<std::uint16_t>((static_cast<std::uint16_t>(raw[0]) << 8) |
                                     raw[1]);
      if (counts == 0xFFFFU) {
        setInvalidReading(snapshot_, Metric::Illuminance,
                          "SENSOR_OUT_OF_RANGE",
                          "BH1750 reported an overflow reading");
      } else {
        (void)setNumberReading(snapshot_, Metric::Illuminance,
                               bh1750LuxFromRaw(counts));
      }
    }
  }

  out = snapshot_;
  return true;
}

}  // namespace app
