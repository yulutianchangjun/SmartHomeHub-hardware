#pragma once

#include "app/INvsStore.h"

namespace app {

// ESP32 Preferences-backed byte-blob store. Uses the existing "smartenv"
// namespace; provisioning uses its own keys and never touches Phase 4 keys.
class Esp32NvsStore final : public INvsStore {
 public:
  NvsResult read(const char* key, std::vector<std::uint8_t>& out) override;
  bool write(const char* key, const std::uint8_t* data,
             std::size_t length) override;
  bool remove(const char* key) override;
};

}  // namespace app
