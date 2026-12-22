#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace app {

enum class NvsResult {
  kOk,
  kNotFound,
  kError,
};

// Minimal key/value byte-blob port over non-volatile storage. The ESP32
// adapter wraps Preferences; host tests use an in-memory fake with failure
// injection. Callers own the serialized record format.
class INvsStore {
 public:
  virtual ~INvsStore() = default;
  // On kOk, `out` holds the complete blob. On kNotFound/kError `out` is
  // cleared. The caller can distinguish a missing key from an I/O failure.
  virtual NvsResult read(const char* key, std::vector<std::uint8_t>& out) = 0;
  // Replaces the whole blob for `key`. Returns true only when the write
  // reports success; callers must read back and compare for durability.
  virtual bool write(const char* key, const std::uint8_t* data,
                     std::size_t length) = 0;
  // True when the key was removed or was already absent.
  virtual bool remove(const char* key) = 0;
};

}  // namespace app
