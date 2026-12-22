#pragma once

#include <cstddef>
#include <cstdint>

namespace app {

// Port for time and randomness. Firmware implements it with Arduino/ESP-IDF
// facilities; host tests use a deterministic fake so reconnect timing and
// restart delays do not depend on wall-clock time.
class IClock {
 public:
  virtual ~IClock() = default;
  virtual std::uint32_t millis() const = 0;
  virtual std::int64_t epochMs() const = 0;
  virtual std::uint64_t uptimeMs() const = 0;
  virtual std::uint32_t randomUint32() = 0;
  virtual void fillRandomBytes(std::uint8_t* out, std::size_t length) = 0;
};

}  // namespace app
