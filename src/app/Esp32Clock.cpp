#include "app/Esp32Clock.h"

#include <Arduino.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <sys/time.h>

namespace app {

std::uint32_t Esp32Clock::millis() const {
  return static_cast<std::uint32_t>(::millis());
}

std::int64_t Esp32Clock::epochMs() const {
  struct timeval tv {};
  gettimeofday(&tv, nullptr);
  return static_cast<std::int64_t>(tv.tv_sec) * 1000 +
         static_cast<std::int64_t>(tv.tv_usec) / 1000;
}

std::uint64_t Esp32Clock::uptimeMs() const {
  return static_cast<std::uint64_t>(esp_timer_get_time() / 1000);
}

std::uint32_t Esp32Clock::randomUint32() { return esp_random(); }

void Esp32Clock::fillRandomBytes(std::uint8_t* out, std::size_t length) {
  if (out != nullptr && length > 0) {
    esp_fill_random(out, length);
  }
}

}  // namespace app
