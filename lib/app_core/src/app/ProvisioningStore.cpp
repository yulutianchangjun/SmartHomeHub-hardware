#include "app/ProvisioningStore.hpp"

#include <string>
#include <utility>
#include <vector>

namespace app {
namespace {

bool readBackEquals(INvsStore& nvs, const char* key,
                    const std::vector<std::uint8_t>& expected) {
  std::vector<std::uint8_t> actual;
  return nvs.read(key, actual) == NvsResult::kOk && actual == expected;
}

}  // namespace

ProvisioningStore::ProvisioningStore(INvsStore& nvs) : nvs_(nvs) {}

bool ProvisioningStore::load(ProvisioningConfig& out) const {
  std::vector<std::uint8_t> blob;
  if (nvs_.read(kRecordKey, blob) != NvsResult::kOk) {
    return false;
  }
  ProvisioningConfig candidate;
  std::string error;
  if (!deserializeProvisioningRecord(blob, candidate, error)) {
    return false;
  }
  out = std::move(candidate);
  return true;
}

bool ProvisioningStore::save(const ProvisioningConfig& config) const {
  std::vector<std::uint8_t> blob;
  std::string error;
  if (!serializeProvisioningRecord(config, blob, error)) {
    return false;
  }

  std::vector<std::uint8_t> backup;
  const bool hadBackup = nvs_.read(kRecordKey, backup) == NvsResult::kOk;

  // Best-effort rollback: restores the previous live record byte-for-byte, or
  // tries to leave the live key absent when there was no readable backup.
  auto rollback = [this, &backup, hadBackup]() {
    if (hadBackup && !backup.empty() &&
        nvs_.write(kRecordKey, backup.data(), backup.size()) &&
        readBackEquals(nvs_, kRecordKey, backup)) {
      return;
    }
    nvs_.remove(kRecordKey);
  };

  // 1. Stage the new blob and prove the storage actually retained it.
  if (!nvs_.write(kStagingKey, blob.data(), blob.size()) ||
      !readBackEquals(nvs_, kStagingKey, blob)) {
    nvs_.remove(kStagingKey);
    return false;
  }

  // 2. Erase the live record and verify it is really gone before writing.
  if (!nvs_.remove(kRecordKey)) {
    nvs_.remove(kStagingKey);
    return false;
  }
  {
    std::vector<std::uint8_t> probe;
    if (nvs_.read(kRecordKey, probe) != NvsResult::kNotFound) {
      rollback();
      nvs_.remove(kStagingKey);
      return false;
    }
  }

  // 3. Write and read back the new live record. Any failure restores the old
  //    record (or leaves the live key absent) and reports false.
  if (!nvs_.write(kRecordKey, blob.data(), blob.size()) ||
      !readBackEquals(nvs_, kRecordKey, blob)) {
    rollback();
    nvs_.remove(kStagingKey);
    return false;
  }

  // 4. The live record is durable. Staging cleanup is best-effort; a leftover
  //    staging key is ignored by load() and removed by the next save/clear.
  nvs_.remove(kStagingKey);
  return true;
}

bool ProvisioningStore::clear() const {
  bool ok = true;
  std::vector<std::uint8_t> probe;

  if (!nvs_.remove(kRecordKey)) {
    ok = false;
  }
  probe.clear();
  if (nvs_.read(kRecordKey, probe) != NvsResult::kNotFound) {
    ok = false;
  }

  if (!nvs_.remove(kStagingKey)) {
    ok = false;
  }
  probe.clear();
  if (nvs_.read(kStagingKey, probe) != NvsResult::kNotFound) {
    ok = false;
  }
  return ok;
}

StartupNetworkSelection resolveStartupNetwork(
    ProvisioningStore& store, const ProvisioningConfig& compiledDefaults) {
  StartupNetworkSelection selection;
  ProvisioningConfig fromNvs;
  if (store.load(fromNvs)) {
    selection.config = std::move(fromNvs);
    selection.source = StartupConfigSource::kNvs;
    return selection;
  }
  if (validateProvisioningConfig(compiledDefaults, selection.error)) {
    selection.config = compiledDefaults;
    selection.source = StartupConfigSource::kCompiledDefaults;
    return selection;
  }
  selection.source = StartupConfigSource::kNone;
  return selection;
}

}  // namespace app
