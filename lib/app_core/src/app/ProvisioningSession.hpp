#pragma once

#include <cstdint>
#include <string>

#include "app/IClock.h"
#include "app/IWifiProvisioning.h"
#include "app/ProvisioningStore.hpp"

namespace app {

// Shared, host-testable orchestration of local provisioning. The ESP32 portal
// forwards raw form bodies to onSave()/onClear(); this class parses, validates,
// persists, and schedules a short non-blocking restart delay. It is the same
// handler App uses on the device.
class ProvisioningSession final : public IProvisioningRequestHandler {
 public:
  static constexpr std::uint32_t kRestartDelayMs = 1500;

  ProvisioningSession(IWifiProvisioning& portal, ProvisioningStore& store,
                      IClock& clock);

  // Starts the non-blocking setup portal. Returns false when the radio/HTTP
  // server could not start; App retries later instead of blocking.
  bool begin(const std::string& apName);
  // Services DNS/HTTP once; must never wait for a client or form submission.
  void poll();
  void end();
  bool active() const { return portal_.isRunning(); }
  bool restartScheduled() const { return restartScheduled_; }
  bool restartDue() const;
  const std::string& lastError() const { return lastError_; }

  ProvisioningResponse onSave(const std::string& formBody) override;
  ProvisioningResponse onClear() override;

 private:
  IWifiProvisioning& portal_;
  ProvisioningStore& store_;
  IClock& clock_;
  bool restartScheduled_ = false;
  std::uint32_t restartAtMs_ = 0;
  std::string lastError_;
};

}  // namespace app
