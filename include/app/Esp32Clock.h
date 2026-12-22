#pragma once

#include "app/IClock.h"

namespace app {

// ESP32 implementation of IClock: Arduino millis(), gettimeofday() epoch time,
// esp_timer uptime and the hardware RNG used for UUIDv4/jitter.
class Esp32Clock final : public IClock {
 public:
  std::uint32_t millis() const override;
  std::int64_t epochMs() const override;
  std::uint64_t uptimeMs() const override;
  std::uint32_t randomUint32() override;
  void fillRandomBytes(std::uint8_t* out, std::size_t length) override;
};

}  // namespace app
