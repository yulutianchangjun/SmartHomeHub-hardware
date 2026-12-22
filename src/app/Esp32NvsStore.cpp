#include "app/Esp32NvsStore.h"

#include <Arduino.h>
#include <Preferences.h>

namespace app {
namespace {

constexpr const char* kNvsNamespace = "smartenv";

}  // namespace

NvsResult Esp32NvsStore::read(const char* key,
                              std::vector<std::uint8_t>& out) {
  out.clear();
  if (key == nullptr || key[0] == '\0') {
    return NvsResult::kError;
  }
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, true)) {
    return NvsResult::kError;
  }
  if (!prefs.isKey(key)) {
    prefs.end();
    return NvsResult::kNotFound;
  }
  const std::size_t length = prefs.getBytesLength(key);
  if (length == 0) {
    prefs.end();
    return NvsResult::kError;
  }
  out.resize(length);
  const std::size_t got = prefs.getBytes(key, out.data(), length);
  prefs.end();
  if (got != length) {
    out.clear();
    return NvsResult::kError;
  }
  return NvsResult::kOk;
}

bool Esp32NvsStore::write(const char* key, const std::uint8_t* data,
                          std::size_t length) {
  if (key == nullptr || key[0] == '\0' || data == nullptr || length == 0) {
    return false;
  }
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, false)) {
    return false;
  }
  const std::size_t written = prefs.putBytes(key, data, length);
  prefs.end();
  return written == length;
}

bool Esp32NvsStore::remove(const char* key) {
  if (key == nullptr || key[0] == '\0') {
    return false;
  }
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, false)) {
    return false;
  }
  if (!prefs.isKey(key)) {
    prefs.end();
    return true;
  }
  const bool removed = prefs.remove(key);
  prefs.end();
  return removed;
}

}  // namespace app
