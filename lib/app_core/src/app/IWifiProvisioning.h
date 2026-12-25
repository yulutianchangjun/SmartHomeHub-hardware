#pragma once

#include <string>

#include "app/ProvisioningConfig.hpp"

namespace app {

// Result returned to the local portal. Messages are fixed, human-readable text
// and must never contain a Wi-Fi or MQTT secret.
struct ProvisioningResponse {
  bool ok = false;
  bool cleared = false;
  bool restartScheduled = false;
  std::string message;
};

// Application-side callback used by the local setup portal. Implemented by
// ProvisioningSession in the shared core, so parsing, validation and NVS
// persistence are identical for every portal transport.
class IProvisioningRequestHandler {
 public:
  virtual ~IProvisioningRequestHandler() = default;
  virtual ProvisioningResponse onSave(const std::string& formBody) = 0;
  virtual ProvisioningResponse onClear() = 0;
};

// Port for the local configuration entry point (ESP32: transient SoftAP +
// captive HTTP portal). The methods are non-blocking apart from the short
// radio actions performed by begin(); poll() must return promptly.
class IWifiProvisioning {
 public:
  virtual ~IWifiProvisioning() = default;
  virtual bool begin(const std::string& apName,
                     IProvisioningRequestHandler& handler) = 0;
  virtual void poll() = 0;
  virtual void end() = 0;
  virtual bool isRunning() const = 0;
  virtual std::string accessPointName() const = 0;
  virtual std::string portalUrl() const = 0;

  // Optional, implementation-defined form prefill. Secrets must never be
  // rendered back into the HTML; an implementation may use them only to keep
  // unchanged password fields on submit. Transports without a form ignore it.
  virtual void setFormPrefill(const ProvisioningConfig&, bool) {}
};

}  // namespace app
