#pragma once

#include <string>

#include "app/Automation.hpp"

namespace app {

// Persists the complete applied automation snapshot (raw validated payload and
// automationVersion) and nothing else. Runtime state (active flags and
// lastTriggeredAt) is intentionally RAM-only and never restored after reboot.
class AutomationStore {
 public:
  // True only when a CRC-valid record exists, parses under the supplied device
  // capabilities and its stored version matches the envelope version.
  bool load(AutomationSnapshot& out,
            const AutomationCapabilities& capabilities) const;
  // Atomically replaces one NVS blob, then reads it back and verifies the
  // header, payload length, CRCs and version. The caller commits in memory only
  // after this returns true.
  bool save(const AutomationSnapshot& snapshot,
            const std::string& payload) const;
};

}  // namespace app
