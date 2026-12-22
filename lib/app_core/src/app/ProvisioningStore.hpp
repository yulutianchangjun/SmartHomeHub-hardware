#pragma once

#include "app/INvsStore.h"
#include "app/ProvisioningConfig.hpp"

namespace app {

// NVS persistence for the network provisioning record. The serialized record
// is checksummed and validated on every load. The store keeps the live key and
// a staging key and verifies every write by reading it back:
//   validate -> serialize -> stage+verify -> erase live+verify absent ->
//   write live+verify -> remove staging.
// If a step after the erase fails, the previous blob is restored (or the live
// key is removed when no backup existed), so a failed save never becomes the
// active configuration. The two keys do not overlap Phase 4's runtime_cfg or
// automation_cfg records.
class ProvisioningStore {
 public:
  static constexpr const char* kRecordKey = "net_cfg";
  static constexpr const char* kStagingKey = "net_cfg_new";

  explicit ProvisioningStore(INvsStore& nvs);

  // Missing, corrupt or invalid records return false and leave `out` intact.
  bool load(ProvisioningConfig& out) const;
  // Returns true only after the new record is read back exactly. On false it
  // attempts to restore the previous live record (or remove live when none was
  // readable); the caller must keep its current in-memory configuration. Like
  // any best-effort rollback, it cannot recover if the storage keeps failing.
  bool save(const ProvisioningConfig& config) const;
  // Removes both live and staging keys and verifies both are absent. Clearing
  // an already-empty store succeeds.
  bool clear() const;

 private:
  INvsStore& nvs_;
};

enum class StartupConfigSource {
  kNone,
  kNvs,
  kCompiledDefaults,
};

struct StartupNetworkSelection {
  ProvisioningConfig config;
  StartupConfigSource source = StartupConfigSource::kNone;
  std::string error;
  bool usable() const { return source != StartupConfigSource::kNone; }
};

// Pure boot decision shared by App and host tests. A valid NVS record always
// wins. If NVS is absent/corrupt, valid compiled defaults are an explicit
// fallback; otherwise the device must enter local provisioning instead of
// stopping the main loop. Error text never contains a credential value.
StartupNetworkSelection resolveStartupNetwork(
    ProvisioningStore& store, const ProvisioningConfig& compiledDefaults);

}  // namespace app
