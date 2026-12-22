#pragma once

#include "app/ConfigController.hpp"

namespace app {

// Persists only the applied runtime configuration (version, telemetry and
// heartbeat intervals) in NVS. Other values stay build-time configuration.
class ConfigStore {
 public:
  // Returns true and replaces `out` only when a valid, CRC-checked record
  // exists. Missing/corrupt records leave `out` untouched.
  bool load(RuntimeConfig& out) const;
  // Writes then reads back the record, including CRC validation. Returns false
  // on any NVS error; the caller then must keep its previous running config.
  bool save(const RuntimeConfig& config) const;
};

}  // namespace app
