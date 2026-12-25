#pragma once

#include <DNSServer.h>
#include <WebServer.h>

#include <string>

#include "app/IWifiProvisioning.h"

namespace app {

// ESP32 SoftAP + captive portal provisioning. Uses the WebServer and DNSServer
// libraries bundled with the Arduino ESP32 core: no extra dependency is added.
// The portal is intentionally local-only (setup AP, no station mode) and serves
// an HTML form whose POST is passed to the injected ProvisioningSession (via
// IProvisioningRequestHandler) for parsing, validation and NVS persistence.
// HTTP bodies, Wi-Fi passwords and MQTT passwords are never logged.
class Esp32WifiProvisioning final : public IWifiProvisioning {
 public:
  Esp32WifiProvisioning();

  bool begin(const std::string& apName,
             IProvisioningRequestHandler& handler) override;
  void poll() override;
  void end() override;
  bool isRunning() const override { return running_; }
  std::string accessPointName() const override { return accessPointName_; }
  std::string portalUrl() const override { return portalUrl_; }
  void setFormPrefill(const ProvisioningConfig& config,
                      bool available) override;

 private:
  void handleRoot();
  void handleSave();
  void handleClear();
  void handleNotFound();
  void sendResult(const ProvisioningResponse& response);
  std::string collectSubmittedBody();
  std::string renderPortalPage() const;

  WebServer server_;
  DNSServer dns_;
  IProvisioningRequestHandler* handler_ = nullptr;
  bool running_ = false;
  std::string accessPointName_;
  std::string portalUrl_;
  ProvisioningConfig formPrefill_;
  bool hasFormPrefill_ = false;
};

}  // namespace app
