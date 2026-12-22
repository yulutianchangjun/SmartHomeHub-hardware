#include "app/ProvisioningSession.hpp"

namespace app {

ProvisioningSession::ProvisioningSession(IWifiProvisioning& portal,
                                         ProvisioningStore& store,
                                         IClock& clock)
    : portal_(portal), store_(store), clock_(clock) {}

bool ProvisioningSession::begin(const std::string& apName) {
  lastError_.clear();
  if (portal_.isRunning()) {
    return true;
  }
  if (!portal_.begin(apName, *this)) {
    lastError_ = "setup portal failed to start";
    return false;
  }
  return true;
}

void ProvisioningSession::poll() {
  if (!portal_.isRunning()) {
    return;
  }
  portal_.poll();
}
void ProvisioningSession::end() { portal_.end(); }

bool ProvisioningSession::restartDue() const {
  return restartScheduled_ &&
         static_cast<std::int32_t>(clock_.millis() - restartAtMs_) >= 0;
}

ProvisioningResponse ProvisioningSession::onSave(const std::string& formBody) {
  ProvisioningResponse response;
  if (restartScheduled_) {
    response.message =
        "Restart is already pending; the saved configuration is locked.";
    return response;
  }
  ProvisioningConfig config;
  std::string error;
  if (!parseProvisioningForm(formBody, config, error)) {
    lastError_ = error;
    response.message = "配置无效：" + error;
    return response;
  }
  if (!store_.save(config)) {
    lastError_ = "NVS write/read-back verification failed";
    response.message =
        "保存失败：NVS 写入或回读校验失败，旧配置保持不变。";
    return response;
  }
  restartScheduled_ = true;
  restartAtMs_ = clock_.millis() + kRestartDelayMs;
  response.ok = true;
  response.restartScheduled = true;
  response.message =
      "配置已保存到 NVS 并回读校验通过；设备将在约 1.5 秒后重启并连接所配置的 "
      "EMQX MQTT broker。";
  return response;
}

ProvisioningResponse ProvisioningSession::onClear() {
  ProvisioningResponse response;
  if (restartScheduled_) {
    response.message =
        "Restart is already pending; the saved configuration is locked.";
    return response;
  }
  if (!store_.clear()) {
    lastError_ = "NVS clear/read-back verification failed";
    response.message = "清除失败：NVS 删除或回读校验失败。";
    return response;
  }
  restartScheduled_ = true;
  restartAtMs_ = clock_.millis() + kRestartDelayMs;
  response.ok = true;
  response.cleared = true;
  response.restartScheduled = true;
  response.message =
      "已清除 NVS 中保存的配网配置；设备将在约 1.5 秒后重启。";
  return response;
}

}  // namespace app
