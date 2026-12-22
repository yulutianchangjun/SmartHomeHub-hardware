#include "app/Esp32WifiProvisioning.h"

#include <Arduino.h>
#include <WiFi.h>

#include <string>

#include "app/ProvisioningConfig.hpp"

namespace app {
namespace {

const char kPortalPage[] PROGMEM = R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>SmartHomeHub 本地配网</title>
<style>
body{font-family:system-ui,-apple-system,"Segoe UI",sans-serif;margin:0;background:#f3f6fa;color:#17212b}
main{max-width:560px;margin:0 auto;padding:20px}
h1{font-size:1.5rem;margin:.4rem 0 1rem}
section{background:#fff;border:1px solid #dbe3ec;border-radius:12px;padding:16px;margin-bottom:16px}
p{line-height:1.55}
label{display:block;font-weight:600;margin:12px 0 4px}
input{box-sizing:border-box;width:100%;padding:10px;border:1px solid #aebccb;border-radius:8px;font-size:1rem}
button{margin-top:16px;padding:11px 18px;border:0;border-radius:8px;background:#1565c0;color:#fff;font-size:1rem;font-weight:600}
button.secondary{background:#fff;color:#a12626;border:1px solid #d99}
.hint{font-size:.9rem;color:#455a64}
code{background:#eef3f8;padding:1px 4px;border-radius:4px}
</style></head><body><main>
<h1>SmartHomeHub 本地配网</h1>
<section>
<p>这是设备临时开启的配网 AP 页面。保存后设备会重启，连接所填 Wi-Fi 并连接所填的
<strong>EMQX MQTT Broker</strong>。固件只通过 MQTT broker 与后端交换消息，不访问后端 HTTP API。</p>
<form method="POST" action="/save">
<label for="wifiSsid">Wi-Fi SSID（区分大小写）</label>
<input id="wifiSsid" name="wifiSsid" maxlength="32" required autocomplete="off" autocapitalize="none">
<label for="wifiPassword">Wi-Fi 密码（开放网络留空）</label>
<input id="wifiPassword" name="wifiPassword" type="password" maxlength="64" autocomplete="new-password">
<label for="brokerHost">EMQX MQTT Broker 主机名或 IPv4</label>
<input id="brokerHost" name="brokerHost" maxlength="253" required placeholder="broker.emqx.io" autocapitalize="none" autocomplete="off">
<label for="brokerPort">EMQX MQTT 端口</label>
<input id="brokerPort" name="brokerPort" type="number" min="1" max="65535" value="1883" required>
<label for="brokerUsername">MQTT 用户名（如 broker 需要）</label>
<input id="brokerUsername" name="brokerUsername" maxlength="128" autocomplete="off">
<label for="brokerPassword">MQTT 密码（如 broker 需要）</label>
<input id="brokerPassword" name="brokerPassword" type="password" maxlength="128" autocomplete="new-password">
<label for="deviceId">Device ID（3-32 位小写字母、数字、连字符）</label>
<input id="deviceId" name="deviceId" maxlength="32" required placeholder="esp32-main" autocapitalize="none" autocomplete="off">
<label for="sntpServer">SNTP 服务器</label>
<input id="sntpServer" name="sntpServer" maxlength="253" value="pool.ntp.org" autocapitalize="none" autocomplete="off">
<button type="submit">保存并重启</button>
</form>
<form method="POST" action="/clear" onsubmit="return confirm('确定清除 NVS 中保存的配网配置吗？');">
<button type="submit" class="secondary">清除已保存的配置</button>
</form>
</section>
<section class="hint">
<p>字段规则：SSID 为 1-32 字节；Wi-Fi 密码留空（开放）或 8-63 个可打印 ASCII 字符 / 64 位十六进制；
brokerHost 只填主机名或 IPv4（不带 mqtt://、端口或路径）；brokerPort 为 1-65535。
deviceId 必须与后端为设备登记的一致。保存后配置写入 NVS 并回读校验，重启前不会生效。</p>
<p>安全提示：这是仅用于近距离配网的开放临时 AP，页面和提交的凭据经本地 HTTP 明文传输；
配网完成后请断开本 AP。不要在公共或不信任的 Wi-Fi 环境进行配网，也不要将密码写入日志或截图。</p>
</section>
</main></body></html>)HTML";

std::string escapeHtml(const std::string& input) {
  std::string out;
  out.reserve(input.size());
  for (const char ch : input) {
    switch (ch) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out.push_back(ch); break;
    }
  }
  return out;
}

std::string encodeComponent(const String& value) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(static_cast<std::size_t>(value.length()));
  for (std::size_t i = 0; i < static_cast<std::size_t>(value.length()); ++i) {
    const unsigned char c = static_cast<unsigned char>(value[i]);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  return out;
}

std::string buildResultPage(const ProvisioningResponse& response) {
  std::string page;
  page.reserve(1400);
  page +=
      "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>SmartHomeHub 配网结果</title><style>"
      "body{font-family:system-ui,-apple-system,\"Segoe UI\",sans-serif;"
      "margin:0;background:#f3f6fa;color:#17212b}main{max-width:560px;"
      "margin:0 auto;padding:24px}h1{font-size:1.4rem}section{background:#fff;"
      "border:1px solid #dbe3ec;border-radius:12px;padding:18px}p{line-height:1.6}"
      "a{display:inline-block;margin-top:14px;padding:10px 16px;border-radius:8px;"
      "background:#1565c0;color:#fff;text-decoration:none}</style></head><body><main>"
      "<h1>";
  page += response.ok ? "配置已处理" : "配置未保存";
  page += "</h1><section><p>";
  page += escapeHtml(response.message);
  page += "</p><a href=\"/\">返回配网页面</a></section></main></body></html>";
  return page;
}

}  // namespace

Esp32WifiProvisioning::Esp32WifiProvisioning() : server_(80) {
  server_.on("/", HTTP_GET, [this]() { handleRoot(); });
  server_.on("/save", HTTP_POST, [this]() { handleSave(); });
  server_.on("/clear", HTTP_POST, [this]() { handleClear(); });
  server_.onNotFound([this]() { handleNotFound(); });
}

bool Esp32WifiProvisioning::begin(const std::string& apName,
                                  IProvisioningRequestHandler& handler) {
  if (running_) {
    return true;
  }
  if (apName.empty()) {
    return false;
  }
  handler_ = &handler;
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAPdisconnect(true);
  if (!WiFi.softAP(apName.c_str(), nullptr, 1, 0, 4)) {
    WiFi.mode(WIFI_OFF);
    handler_ = nullptr;
    return false;
  }
  const IPAddress ip = WiFi.softAPIP();
  if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    handler_ = nullptr;
    return false;
  }
  if (!dns_.start(53, "*", ip)) {
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    handler_ = nullptr;
    return false;
  }
  server_.begin();
  accessPointName_ = apName;
  portalUrl_ = "http://";
  portalUrl_ += ip.toString().c_str();
  portalUrl_ += "/";
  running_ = true;
  return true;
}

void Esp32WifiProvisioning::poll() {
  if (!running_) {
    return;
  }
  dns_.processNextRequest();
  server_.handleClient();
}

void Esp32WifiProvisioning::end() {
  if (!running_) {
    return;
  }
  server_.stop();
  dns_.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  handler_ = nullptr;
  running_ = false;
}

void Esp32WifiProvisioning::handleRoot() {
  server_.sendHeader("Cache-Control", "no-store");
  server_.send_P(200, PSTR("text/html; charset=utf-8"), kPortalPage);
}

std::string Esp32WifiProvisioning::collectSubmittedBody() {
  if (server_.hasArg("plain") && server_.args() == 1) {
    const String plain = server_.arg("plain");
    return std::string(plain.c_str(), plain.length());
  }
  std::string body;
  const int count = server_.args();
  for (int i = 0; i < count; ++i) {
    if (!body.empty()) {
      body.push_back('&');
    }
    body += encodeComponent(server_.argName(i));
    body.push_back('=');
    body += encodeComponent(server_.arg(i));
  }
  return body;
}

void Esp32WifiProvisioning::sendResult(const ProvisioningResponse& response) {
  const std::string page = buildResultPage(response);
  server_.sendHeader("Cache-Control", "no-store");
  server_.send(response.ok ? 200 : 400, "text/html; charset=utf-8",
               String(page.c_str()));
}

void Esp32WifiProvisioning::handleSave() {
  if (handler_ == nullptr) {
    ProvisioningResponse unavailable;
    unavailable.message = "Provisioning handler is not ready.";
    sendResult(unavailable);
    return;
  }
  const std::string body = collectSubmittedBody();
  if (body.size() > kProvisioningFormMaxBytes) {
    ProvisioningResponse tooLarge;
    tooLarge.message = "请求过大：表单超过 4096 字节上限。";
    sendResult(tooLarge);
    return;
  }
  sendResult(handler_->onSave(body));
}

void Esp32WifiProvisioning::handleClear() {
  if (handler_ == nullptr) {
    ProvisioningResponse unavailable;
    unavailable.message = "Provisioning handler is not ready.";
    sendResult(unavailable);
    return;
  }
  sendResult(handler_->onClear());
}

void Esp32WifiProvisioning::handleNotFound() {
  if (portalUrl_.empty()) {
    server_.send(404, "text/plain; charset=utf-8", "Not found");
    return;
  }
  server_.sendHeader("Location", String(portalUrl_.c_str()), true);
  server_.sendHeader("Cache-Control", "no-store");
  server_.send(302, "text/plain; charset=utf-8", "Redirecting to setup portal");
}

}  // namespace app
