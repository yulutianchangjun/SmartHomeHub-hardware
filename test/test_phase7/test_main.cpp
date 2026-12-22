#include <unity.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "app/IClock.h"
#include "app/IMqttTransport.h"
#include "app/INvsStore.h"
#include "app/IWifiLink.h"
#include "app/IWifiProvisioning.h"
#include "app/ProvisioningConfig.hpp"
#include "app/ProvisioningSession.hpp"
#include "app/ProvisioningStore.hpp"
#include "app/ReconnectScheduler.hpp"

using namespace app;

namespace {

using Fields = std::vector<std::pair<std::string, std::string>>;

ProvisioningConfig validBaseConfig() {
  ProvisioningConfig config;
  config.wifiSsid = "greenhouse-lab";
  config.wifiPassword = "correct-horse";
  config.brokerHost = "broker.emqx.io";
  config.brokerPort = 1883;
  config.brokerUsername = "school-demo";
  config.brokerPassword = "mqtt-test-secret";
  config.deviceId = "esp32-main";
  config.sntpServer = "pool.ntp.org";
  return config;
}

Fields validFields() {
  return {
      {"wifiSsid", "greenhouse-lab"},
      {"wifiPassword", "correct-horse"},
      {"brokerHost", "broker.emqx.io"},
      {"brokerPort", "1883"},
      {"brokerUsername", "school-demo"},
      {"brokerPassword", "mqtt-test-secret"},
      {"deviceId", "esp32-main"},
      {"sntpServer", "pool.ntp.org"},
  };
}

void setField(Fields& fields, const std::string& key, const std::string& value) {
  for (auto& field : fields) {
    if (field.first == key) {
      field.second = value;
      return;
    }
  }
  fields.emplace_back(key, value);
}

void removeField(Fields& fields, const std::string& key) {
  fields.erase(std::remove_if(fields.begin(), fields.end(),
                              [&key](const Fields::value_type& field) {
                                return field.first == key;
                              }),
               fields.end());
}

std::string urlEncode(const std::string& input) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : input) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  return out;
}

std::string encodeForm(const Fields& fields) {
  std::string body;
  for (const auto& field : fields) {
    if (!body.empty()) {
      body.push_back('&');
    }
    body += urlEncode(field.first);
    body.push_back('=');
    body += urlEncode(field.second);
  }
  return body;
}

std::string validForm() { return encodeForm(validFields()); }

std::string maxHostname() {
  return std::string(63, 'a') + "." + std::string(63, 'b') + "." +
         std::string(63, 'c') + "." + std::string(61, 'd');
}

// 254 bytes: three 63-byte labels, a dot after each, and a 62-byte final label.
std::string hostnameOneByteTooLong() {
  return std::string(63, 'a') + "." + std::string(63, 'b') + "." +
         std::string(63, 'c') + "." + std::string(62, 'd');
}

ProvisioningConfig maximumLengthConfig() {
  ProvisioningConfig config;
  config.wifiSsid = std::string(32, 's');
  config.wifiPassword = std::string(64, 'A');
  config.brokerHost = maxHostname();
  config.brokerPort = 65535;
  config.brokerUsername = std::string(128, 'u');
  config.brokerPassword = std::string(128, 'p');
  config.deviceId = "a" + std::string(31, '1');
  config.sntpServer = maxHostname();
  return config;
}

bool accepts(const ProvisioningConfig& config) {
  std::string error;
  return validateProvisioningConfig(config, error);
}

bool rejectsWithoutLeaking(const ProvisioningConfig& config,
                           const std::string& forbidden = "") {
  std::string error;
  if (validateProvisioningConfig(config, error)) {
    return false;
  }
  if (error.empty()) {
    return false;
  }
  return forbidden.empty() || error.find(forbidden) == std::string::npos;
}

void assertSameConfig(const ProvisioningConfig& expected,
                      const ProvisioningConfig& actual) {
  TEST_ASSERT_EQUAL_STRING(expected.wifiSsid.c_str(), actual.wifiSsid.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.wifiPassword.c_str(),
                           actual.wifiPassword.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.brokerHost.c_str(),
                           actual.brokerHost.c_str());
  TEST_ASSERT_EQUAL_UINT16(expected.brokerPort, actual.brokerPort);
  TEST_ASSERT_EQUAL_STRING(expected.brokerUsername.c_str(),
                           actual.brokerUsername.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.brokerPassword.c_str(),
                           actual.brokerPassword.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.deviceId.c_str(), actual.deviceId.c_str());
  TEST_ASSERT_EQUAL_STRING(expected.sntpServer.c_str(),
                           actual.sntpServer.c_str());
}

std::uint32_t crc32ForTest(const std::uint8_t* data, std::size_t length) {
  std::uint32_t crc = 0xFFFFFFFFUL;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xEDB88320UL : 0UL);
    }
  }
  return ~crc;
}

void putLe32(std::vector<std::uint8_t>& bytes, std::size_t offset,
             std::uint32_t value) {
  bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
  bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
  bytes[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
  bytes[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFU);
}

// ---- Host fakes for the abstract ports -------------------------------------

class FakeNvsStore final : public INvsStore {
 public:
  std::map<std::string, std::vector<std::uint8_t>> data;
  std::map<std::string, int> failNextWrites;
  std::map<std::string, int> corruptNextReadsAfterWrite;
  std::map<std::string, int> corruptNextReads;
  std::map<std::string, int> failNextReads;
  std::map<std::string, int> failNextRemoves;
  std::map<std::string, int> silentRemoveOnce;

  NvsResult read(const char* key, std::vector<std::uint8_t>& out) override {
    out.clear();
    const std::string name = key == nullptr ? std::string() : std::string(key);
    if (consume(failNextReads, name)) {
      return NvsResult::kError;
    }
    const auto it = data.find(name);
    if (it == data.end()) {
      return NvsResult::kNotFound;
    }
    out = it->second;
    if (consume(corruptNextReads, name) && !out.empty()) {
      out[0] = static_cast<std::uint8_t>(out[0] ^ 0x5A);
    }
    return NvsResult::kOk;
  }

  bool write(const char* key, const std::uint8_t* bytes,
             std::size_t length) override {
    const std::string name = key == nullptr ? std::string() : std::string(key);
    if (consume(failNextWrites, name)) {
      return false;
    }
    data[name] = std::vector<std::uint8_t>(bytes, bytes + length);
    if (consume(corruptNextReadsAfterWrite, name)) {
      ++corruptNextReads[name];
    }
    return true;
  }

  bool remove(const char* key) override {
    const std::string name = key == nullptr ? std::string() : std::string(key);
    if (consume(failNextRemoves, name)) {
      return false;
    }
    if (consume(silentRemoveOnce, name)) {
      return true;  // Pretend success, but the key is still there.
    }
    data.erase(name);
    return true;
  }

 private:
  static bool consume(std::map<std::string, int>& counters,
                      const std::string& key) {
    auto it = counters.find(key);
    if (it == counters.end() || it->second <= 0) {
      return false;
    }
    --it->second;
    if (it->second == 0) {
      counters.erase(it);
    }
    return true;
  }
};

class FakeClock final : public IClock {
 public:
  std::uint32_t nowMs = 0;
  std::int64_t nowEpochMs = 1797865796100LL;
  std::uint64_t nowUptimeMs = 0;
  std::uint32_t randomValue = 0;

  std::uint32_t millis() const override { return nowMs; }
  std::int64_t epochMs() const override { return nowEpochMs; }
  std::uint64_t uptimeMs() const override { return nowUptimeMs; }
  std::uint32_t randomUint32() override { return randomValue; }
  void fillRandomBytes(std::uint8_t* out, std::size_t length) override {
    for (std::size_t i = 0; i < length; ++i) {
      out[i] = static_cast<std::uint8_t>(i + 1);
    }
  }
  void advance(std::uint32_t delta) {
    nowMs += delta;
    nowUptimeMs += delta;
    nowEpochMs += delta;
  }
};

class FakeProvisioningPortal final : public IWifiProvisioning {
 public:
  bool failBegin = false;
  bool running = false;
  int beginnings = 0;
  int polls = 0;
  int endings = 0;
  std::string apName;
  IProvisioningRequestHandler* handler = nullptr;

  bool begin(const std::string& name,
             IProvisioningRequestHandler& requestHandler) override {
    ++beginnings;
    if (failBegin) {
      return false;
    }
    running = true;
    apName = name;
    handler = &requestHandler;
    return true;
  }
  void poll() override { ++polls; }
  void end() override {
    ++endings;
    running = false;
    handler = nullptr;
  }
  bool isRunning() const override { return running; }
  std::string accessPointName() const override { return apName; }
  std::string portalUrl() const override { return "http://192.168.4.1/"; }
};

class FakeRequestHandler final : public IProvisioningRequestHandler {
 public:
  ProvisioningResponse onSave(const std::string&) override { return {}; }
  ProvisioningResponse onClear() override { return {}; }
};

// Application-layer fakes for the non-provisioning ports. Instantiating these
// proves the interfaces are usable without Arduino/ESP32 headers.
class FakeClockPort final : public IClock {
 public:
  std::uint32_t millis() const override { return 0; }
  std::int64_t epochMs() const override { return 0; }
  std::uint64_t uptimeMs() const override { return 0; }
  std::uint32_t randomUint32() override { return 0; }
  void fillRandomBytes(std::uint8_t* out, std::size_t length) override {
    std::fill(out, out + length, static_cast<std::uint8_t>(0));
  }
};

class FakeNvsPort final : public INvsStore {
 public:
  NvsResult read(const char*, std::vector<std::uint8_t>& out) override {
    out.clear();
    return NvsResult::kNotFound;
  }
  bool write(const char*, const std::uint8_t*, std::size_t) override {
    return false;
  }
  bool remove(const char*) override { return true; }
};

class FakeWifiLinkPort final : public IWifiLink {
 public:
  void begin(std::uint32_t) override {}
  WifiLinkEvents poll(std::uint32_t) override { return {}; }
  void noteHealthy(std::uint32_t) override {}
};

class FakeMqttPort final : public IMqttTransport {
 public:
  bool connect(const std::string&, const std::string&,
               const std::string&) override {
    return false;
  }
  void close(bool) override {}
  bool isInitialized() const override { return false; }
  bool isConnected() const override { return false; }
  bool publish(const std::string&, const std::string&, bool) override {
    return false;
  }
  bool subscribe(const std::vector<std::string>&) override { return false; }
  PollResult poll(int) override { return PollResult::kTimeout; }
  bool popInbound(Inbound&) override { return false; }
};

// ---- Provisioning form parsing and validation -----------------------------

void test_form_parses_required_optional_fields_and_decodes_values() {
  Fields fields = validFields();
  setField(fields, "wifiSsid", " My Lab ");
  setField(fields, "wifiPassword", "p&ss word");
  setField(fields, "brokerHost", "192.168.1.10");
  setField(fields, "brokerPort", "65535");
  setField(fields, "brokerUsername", "school user");
  setField(fields, "brokerPassword", "s3cr&t=pass");
  setField(fields, "sntpServer", "time.example.org");
  const std::string body = encodeForm(fields);

  ProvisioningConfig parsed;
  std::string error;
  TEST_ASSERT_TRUE(parseProvisioningForm(body, parsed, error));
  TEST_ASSERT_EQUAL_STRING(" My Lab ", parsed.wifiSsid.c_str());
  TEST_ASSERT_EQUAL_STRING("p&ss word", parsed.wifiPassword.c_str());
  TEST_ASSERT_EQUAL_STRING("192.168.1.10", parsed.brokerHost.c_str());
  TEST_ASSERT_EQUAL_UINT16(65535, parsed.brokerPort);
  TEST_ASSERT_EQUAL_STRING("school user", parsed.brokerUsername.c_str());
  TEST_ASSERT_EQUAL_STRING("s3cr&t=pass", parsed.brokerPassword.c_str());
  TEST_ASSERT_EQUAL_STRING("esp32-main", parsed.deviceId.c_str());
  TEST_ASSERT_EQUAL_STRING("time.example.org", parsed.sntpServer.c_str());
  TEST_ASSERT_TRUE(error.empty());
}

void test_form_defaults_and_optional_empty_values() {
  Fields fields = validFields();
  removeField(fields, "wifiPassword");
  removeField(fields, "brokerUsername");
  removeField(fields, "brokerPassword");
  removeField(fields, "sntpServer");
  ProvisioningConfig parsed;
  std::string error;
  TEST_ASSERT_TRUE(parseProvisioningForm(encodeForm(fields), parsed, error));
  TEST_ASSERT_EQUAL_STRING("", parsed.wifiPassword.c_str());
  TEST_ASSERT_EQUAL_STRING("", parsed.brokerUsername.c_str());
  TEST_ASSERT_EQUAL_STRING("", parsed.brokerPassword.c_str());
  TEST_ASSERT_EQUAL_STRING(kDefaultProvisioningSntpServer,
                           parsed.sntpServer.c_str());

  fields = validFields();
  setField(fields, "sntpServer", "");
  setField(fields, "wifiPassword", "");
  setField(fields, "brokerPort", "1");
  setField(fields, "brokerHost", "broker");
  TEST_ASSERT_TRUE(parseProvisioningForm(encodeForm(fields), parsed, error));
  TEST_ASSERT_EQUAL_STRING(kDefaultProvisioningSntpServer,
                           parsed.sntpServer.c_str());
  TEST_ASSERT_EQUAL_STRING("", parsed.wifiPassword.c_str());
  TEST_ASSERT_EQUAL_UINT16(1, parsed.brokerPort);
}

void test_form_decodes_plus_as_space_and_percent_escapes() {
  const std::string body =
      "wifiSsid=My+Lab&wifiPassword=p%26ss+word&brokerHost=broker.emqx.io&"
      "brokerPort=1883&deviceId=esp32-main";
  ProvisioningConfig parsed;
  std::string error;
  TEST_ASSERT_TRUE(parseProvisioningForm(body, parsed, error));
  TEST_ASSERT_EQUAL_STRING("My Lab", parsed.wifiSsid.c_str());
  TEST_ASSERT_EQUAL_STRING("p&ss word", parsed.wifiPassword.c_str());
  TEST_ASSERT_EQUAL_STRING("broker.emqx.io", parsed.brokerHost.c_str());
  TEST_ASSERT_EQUAL_STRING("", parsed.brokerUsername.c_str());
  TEST_ASSERT_EQUAL_STRING("", parsed.brokerPassword.c_str());
  TEST_ASSERT_EQUAL_STRING(kDefaultProvisioningSntpServer,
                           parsed.sntpServer.c_str());
}

void test_form_rejects_malformed_fields_and_duplicates() {
  ProvisioningConfig out = validBaseConfig();
  out.wifiSsid = "UNCHANGED";
  out.brokerPort = 4242;
  const auto rejected = [&out](const std::string& body) {
    std::string error;
    const bool ok = parseProvisioningForm(body, out, error);
    if (ok) {
      return false;
    }
    return !error.empty() && out.wifiSsid == "UNCHANGED" &&
           out.brokerPort == 4242;
  };

  TEST_ASSERT_TRUE(rejected(""));
  TEST_ASSERT_TRUE(rejected(std::string(kProvisioningFormMaxBytes + 1, 'a')));
  TEST_ASSERT_TRUE(rejected(validForm() + "&"));
  TEST_ASSERT_TRUE(rejected(validForm() + "&&wifiPassword=other"));
  TEST_ASSERT_TRUE(rejected(validForm() + "&broken"));
  TEST_ASSERT_TRUE(rejected(validForm() + "&deviceId=esp32-other"));
  TEST_ASSERT_TRUE(rejected(validForm() + "&backendUrl=http%3A%2F%2Fx"));
  TEST_ASSERT_TRUE(rejected(
      "wifiSsid=lab%ZZ&brokerHost=broker.emqx.io&brokerPort=1883&"
      "deviceId=esp32-main"));
  TEST_ASSERT_TRUE(rejected(
      "wifiSsid=lab%2&brokerHost=broker.emqx.io&brokerPort=1883&"
      "deviceId=esp32-main"));

  Fields fields = validFields();
  removeField(fields, "wifiSsid");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  fields = validFields();
  removeField(fields, "brokerHost");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  fields = validFields();
  removeField(fields, "brokerPort");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  fields = validFields();
  removeField(fields, "deviceId");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));

  fields = validFields();
  setField(fields, "brokerPort", "0");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerPort", "65536");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerPort", "-1");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerPort", "1883x");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerPort", "");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));

  fields = validFields();
  setField(fields, "brokerHost", "mqtt://broker.emqx.io");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerHost", "broker.emqx.io:1883");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
  setField(fields, "brokerHost", "http://backend.example");
  TEST_ASSERT_TRUE(rejected(encodeForm(fields)));
}

void test_validation_rejects_bad_hosts_ids_passwords_and_boundaries() {
  ProvisioningConfig config = validBaseConfig();
  TEST_ASSERT_TRUE(accepts(config));

  config = validBaseConfig();
  config.brokerHost = "mqtt://broker.emqx.io";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "broker.emqx.io:1883";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "broker.emqx.io/mqtt";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = " broker.emqx.io";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "broker_iot.emqx.io";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "-broker.emqx.io";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "broker.emqx.io.";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "256.1.1.1";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "192.168.1";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "192.168.01.1";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = hostnameOneByteTooLong();
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerHost = "";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));

  config = validBaseConfig();
  config.brokerPort = 0;
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));

  config = validBaseConfig();
  config.wifiSsid = std::string(33, 's');
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.wifiSsid = "";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.wifiSsid = "bad\nssid";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));

  config = validBaseConfig();
  config.wifiPassword = "short7!";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config, "short7!"));
  config.wifiPassword = std::string(64, 'g');
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config, std::string(64, 'g')));
  config.wifiPassword = std::string(65, 'a');
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.wifiPassword = std::string(63, 'a') + '\x7F';
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.wifiPassword = "";
  TEST_ASSERT_TRUE(accepts(config));
  config.wifiPassword = "12345678";
  TEST_ASSERT_TRUE(accepts(config));
  config.wifiPassword = std::string(63, 'z');
  TEST_ASSERT_TRUE(accepts(config));
  config.wifiPassword = std::string(64, 'a');
  TEST_ASSERT_TRUE(accepts(config));
  config.wifiPassword = std::string(64, 'A');
  TEST_ASSERT_TRUE(accepts(config));

  config = validBaseConfig();
  config.brokerUsername = std::string(129, 'u');
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerUsername = "user\nname";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerUsername = std::string(128, 'u');
  TEST_ASSERT_TRUE(accepts(config));
  config = validBaseConfig();
  config.brokerPassword = std::string(129, 'p');
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.brokerPassword = "secret\n";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config, "secret"));
  config.brokerPassword = std::string(128, 'p');
  TEST_ASSERT_TRUE(accepts(config));

  config = validBaseConfig();
  config.deviceId = "ESP32-MAIN";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.deviceId = "ab";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.deviceId = "esp32/main";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.deviceId = "a" + std::string(31, '1');
  TEST_ASSERT_TRUE(accepts(config));

  config = validBaseConfig();
  config.sntpServer = "";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.sntpServer = "pool ntp org";
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));
  config.sntpServer = hostnameOneByteTooLong();
  TEST_ASSERT_TRUE(rejectsWithoutLeaking(config));

  config = maximumLengthConfig();
  TEST_ASSERT_TRUE(accepts(config));
}

// ---- NVS record and ProvisioningStore with fake INvsStore ------------------

void test_record_roundtrip_at_maximum_lengths_and_integrity_checks() {
  const ProvisioningConfig original = maximumLengthConfig();
  TEST_ASSERT_TRUE(accepts(original));
  std::vector<std::uint8_t> blob;
  std::string error;
  TEST_ASSERT_TRUE(serializeProvisioningRecord(original, blob, error));
  TEST_ASSERT_EQUAL_UINT32(static_cast<std::uint32_t>(kProvisioningRecordMaxBytes),
                           static_cast<std::uint32_t>(blob.size()));
  TEST_ASSERT_EQUAL_UINT32(926U, static_cast<std::uint32_t>(blob.size()));

  ProvisioningConfig parsed;
  TEST_ASSERT_TRUE(deserializeProvisioningRecord(blob, parsed, error));
  assertSameConfig(original, parsed);

  ProvisioningConfig sentinel = validBaseConfig();
  sentinel.deviceId = "sentinel";
  const std::vector<std::size_t> positions = {0,  4,  6,  8,  24, 28,
                                              32, 35, 36, 100, blob.size() - 1};
  for (const std::size_t position : positions) {
    std::vector<std::uint8_t> corrupted = blob;
    corrupted[position] = static_cast<std::uint8_t>(corrupted[position] ^ 0x01);
    TEST_ASSERT_FALSE(deserializeProvisioningRecord(corrupted, sentinel, error));
    TEST_ASSERT_EQUAL_STRING("sentinel", sentinel.deviceId.c_str());
    TEST_ASSERT_FALSE(error.empty());
  }

  std::vector<std::uint8_t> shorter(blob.begin(), blob.end() - 1);
  TEST_ASSERT_FALSE(deserializeProvisioningRecord(shorter, sentinel, error));
  std::vector<std::uint8_t> longer = blob;
  longer.push_back(0);
  TEST_ASSERT_FALSE(deserializeProvisioningRecord(longer, sentinel, error));
  TEST_ASSERT_FALSE(deserializeProvisioningRecord(
      static_cast<const std::uint8_t*>(nullptr), 0, sentinel, error));

  // Header CRC valid again, but semantic re-validation must reject port 0.
  std::vector<std::uint8_t> semanticallyInvalid = blob;
  semanticallyInvalid[8] = 0;
  semanticallyInvalid[9] = 0;
  putLe32(semanticallyInvalid, 28,
          crc32ForTest(semanticallyInvalid.data(), 28));
  TEST_ASSERT_FALSE(deserializeProvisioningRecord(semanticallyInvalid, sentinel,
                                                  error));
  TEST_ASSERT_TRUE(error.find("brokerPort") != std::string::npos);
  TEST_ASSERT_EQUAL_STRING("sentinel", sentinel.deviceId.c_str());

  ProvisioningConfig invalid = validBaseConfig();
  invalid.brokerPort = 0;
  std::vector<std::uint8_t> untouched = {7, 8, 9};
  TEST_ASSERT_FALSE(serializeProvisioningRecord(invalid, untouched, error));
  TEST_ASSERT_EQUAL_UINT32(3U, static_cast<std::uint32_t>(untouched.size()));
}

void test_store_save_load_clear_roundtrip_and_key_isolation() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  TEST_ASSERT_NOT_EQUAL(0, std::strcmp(ProvisioningStore::kRecordKey,
                                       "runtime_cfg"));
  TEST_ASSERT_NOT_EQUAL(0, std::strcmp(ProvisioningStore::kRecordKey,
                                       "automation_cfg"));
  TEST_ASSERT_NOT_EQUAL(0, std::strcmp(ProvisioningStore::kStagingKey,
                                       "runtime_cfg"));

  const std::vector<std::uint8_t> runtimeBlob = {1, 2, 3, 4};
  const std::vector<std::uint8_t> automationBlob = {9, 8, 7};
  nvs.data["runtime_cfg"] = runtimeBlob;
  nvs.data["automation_cfg"] = automationBlob;

  const ProvisioningConfig first = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(first));
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kRecordKey) == 1);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(first, loaded);

  ProvisioningConfig second = validBaseConfig();
  second.wifiSsid = "new-lab";
  second.wifiPassword = std::string(64, 'b');
  second.brokerHost = "192.168.50.8";
  second.brokerPort = 1884;
  second.brokerUsername = "";
  second.brokerPassword = "";
  second.deviceId = "esp32-other";
  second.sntpServer = "ntp.aliyun.com";
  TEST_ASSERT_TRUE(store.save(second));
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(second, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);

  TEST_ASSERT_TRUE(store.clear());
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kRecordKey) == 0);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);
  TEST_ASSERT_TRUE(store.clear());  // Clearing an empty store is idempotent.
  ProvisioningConfig preserved = validBaseConfig();
  preserved.deviceId = "sentinel";
  TEST_ASSERT_FALSE(store.load(preserved));
  TEST_ASSERT_EQUAL_STRING("sentinel", preserved.deviceId.c_str());
  TEST_ASSERT_TRUE(nvs.data["runtime_cfg"] == runtimeBlob);
  TEST_ASSERT_TRUE(nvs.data["automation_cfg"] == automationBlob);
}

void test_store_load_handles_missing_corrupt_and_io_error_records() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  ProvisioningConfig out = validBaseConfig();
  out.brokerPort = 4242;
  TEST_ASSERT_FALSE(store.load(out));
  TEST_ASSERT_EQUAL_UINT16(4242, out.brokerPort);

  nvs.data[ProvisioningStore::kRecordKey] = {1, 2, 3, 4};
  TEST_ASSERT_FALSE(store.load(out));
  TEST_ASSERT_EQUAL_UINT16(4242, out.brokerPort);

  nvs.failNextReads[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.load(out));
  TEST_ASSERT_EQUAL_UINT16(4242, out.brokerPort);
}

void test_store_staging_write_or_verify_failure_preserves_old_record() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));

  ProvisioningConfig newConfig = validBaseConfig();
  newConfig.deviceId = "esp32-new";

  nvs.failNextWrites[ProvisioningStore::kStagingKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);

  nvs.corruptNextReadsAfterWrite[ProvisioningStore::kStagingKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);

  ProvisioningConfig invalid = validBaseConfig();
  invalid.wifiSsid.clear();
  TEST_ASSERT_FALSE(store.save(invalid));
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
}

void test_store_live_erase_or_erase_verification_failure_preserves_old_record() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));

  ProvisioningConfig newConfig = validBaseConfig();
  newConfig.deviceId = "esp32-new";

  nvs.failNextRemoves[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);

  nvs.silentRemoveOnce[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);
}

void test_store_live_write_or_readback_failure_rolls_back_old_record() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));

  ProvisioningConfig newConfig = validBaseConfig();
  newConfig.deviceId = "esp32-new";

  nvs.failNextWrites[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);

  // The first kRecordKey read in save() is the backup. Corrupt only the
  // read-back that follows the new live write, then let rollback succeed.
  nvs.corruptNextReadsAfterWrite[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(newConfig));
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);
}

void test_store_first_save_failure_leaves_no_live_or_staging_record() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig candidate = validBaseConfig();

  nvs.failNextWrites[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(candidate));
  TEST_ASSERT_TRUE(nvs.data.empty());
  ProvisioningConfig loaded;
  TEST_ASSERT_FALSE(store.load(loaded));

  nvs.corruptNextReadsAfterWrite[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.save(candidate));
  TEST_ASSERT_TRUE(nvs.data.empty());
  TEST_ASSERT_FALSE(store.load(loaded));
}

void test_store_clear_detects_failed_removal_and_cleans_staging() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));

  nvs.silentRemoveOnce[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.clear());
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);

  nvs.failNextRemoves[ProvisioningStore::kRecordKey] = 1;
  TEST_ASSERT_FALSE(store.clear());
  TEST_ASSERT_TRUE(store.load(loaded));

  TEST_ASSERT_TRUE(store.save(oldConfig));
  nvs.data[ProvisioningStore::kStagingKey] = nvs.data[ProvisioningStore::kRecordKey];
  nvs.silentRemoveOnce[ProvisioningStore::kStagingKey] = 1;
  TEST_ASSERT_FALSE(store.clear());
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kRecordKey) == 0);
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 1);

  TEST_ASSERT_TRUE(store.clear());
  TEST_ASSERT_TRUE(nvs.data.count(ProvisioningStore::kStagingKey) == 0);
  TEST_ASSERT_FALSE(store.load(loaded));
}

// ---- Boot selection and non-blocking provisioning session -----------------

void test_startup_selection_prefers_valid_nvs_then_compiled_defaults() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  ProvisioningConfig compiled = validBaseConfig();
  compiled.deviceId = "compiled-device";
  ProvisioningConfig invalidCompiled = validBaseConfig();
  invalidCompiled.wifiPassword = "short7!";

  StartupNetworkSelection selection =
      resolveStartupNetwork(store, invalidCompiled);
  TEST_ASSERT_FALSE(selection.usable());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(StartupConfigSource::kNone),
                        static_cast<int>(selection.source));
  TEST_ASSERT_FALSE(selection.error.empty());
  TEST_ASSERT_TRUE(selection.error.find("short7!") == std::string::npos);

  selection = resolveStartupNetwork(store, compiled);
  TEST_ASSERT_TRUE(selection.usable());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(StartupConfigSource::kCompiledDefaults),
                        static_cast<int>(selection.source));
  assertSameConfig(compiled, selection.config);

  ProvisioningConfig saved = validBaseConfig();
  saved.deviceId = "nvs-device";
  TEST_ASSERT_TRUE(store.save(saved));
  selection = resolveStartupNetwork(store, compiled);
  TEST_ASSERT_TRUE(selection.usable());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(StartupConfigSource::kNvs),
                        static_cast<int>(selection.source));
  assertSameConfig(saved, selection.config);

  nvs.data[ProvisioningStore::kRecordKey] = {0xFF, 0x00, 0x12};
  selection = resolveStartupNetwork(store, compiled);
  TEST_ASSERT_TRUE(selection.usable());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(StartupConfigSource::kCompiledDefaults),
                        static_cast<int>(selection.source));
  assertSameConfig(compiled, selection.config);

  // If the compiled fallback is unusable too, boot selects no network and the
  // caller enters the local portal instead of halting.
  nvs.failNextReads[ProvisioningStore::kRecordKey] = 1;
  selection = resolveStartupNetwork(store, invalidCompiled);
  TEST_ASSERT_FALSE(selection.usable());
}

void test_session_poll_is_nonblocking_and_restart_is_delayed_until_due() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  FakeClock clock;
  clock.nowMs = 5000;
  clock.nowUptimeMs = 5000;
  FakeProvisioningPortal portal;
  ProvisioningSession session(portal, store, clock);

  TEST_ASSERT_FALSE(session.active());
  TEST_ASSERT_TRUE(session.begin("SmartHomeHub-Setup-ABC123"));
  TEST_ASSERT_TRUE(session.active());
  TEST_ASSERT_EQUAL_INT(1, portal.beginnings);
  TEST_ASSERT_EQUAL_STRING("SmartHomeHub-Setup-ABC123",
                           portal.accessPointName().c_str());
  TEST_ASSERT_TRUE(session.begin("ignored-second-name"));
  TEST_ASSERT_EQUAL_INT(1, portal.beginnings);  // Already running: no re-init.

  const std::uint32_t beforePoll = clock.millis();
  session.poll();
  TEST_ASSERT_EQUAL_INT(1, portal.polls);
  TEST_ASSERT_EQUAL_UINT32(beforePoll, clock.millis());
  TEST_ASSERT_FALSE(session.restartScheduled());
  TEST_ASSERT_FALSE(session.restartDue());

  const ProvisioningResponse saved = session.onSave(validForm());
  TEST_ASSERT_TRUE(saved.ok);
  TEST_ASSERT_TRUE(saved.restartScheduled);
  TEST_ASSERT_FALSE(saved.cleared);
  TEST_ASSERT_TRUE(session.restartScheduled());
  TEST_ASSERT_EQUAL_UINT32(5000U + ProvisioningSession::kRestartDelayMs,
                           clock.millis() +
                               ProvisioningSession::kRestartDelayMs);

  clock.advance(ProvisioningSession::kRestartDelayMs - 1);
  TEST_ASSERT_FALSE(session.restartDue());
  session.poll();  // Still just one poll; it returns, it does not wait or spin.
  TEST_ASSERT_EQUAL_INT(2, portal.polls);
  TEST_ASSERT_FALSE(session.restartDue());
  TEST_ASSERT_TRUE(session.active());

  const ProvisioningResponse lockedSave = session.onSave(validForm());
  TEST_ASSERT_FALSE(lockedSave.ok);
  TEST_ASSERT_TRUE(lockedSave.message.find("locked") != std::string::npos);
  const ProvisioningResponse lockedClear = session.onClear();
  TEST_ASSERT_FALSE(lockedClear.ok);
  TEST_ASSERT_TRUE(lockedClear.message.find("locked") != std::string::npos);

  clock.advance(1);
  TEST_ASSERT_TRUE(session.restartDue());
  session.end();
  TEST_ASSERT_FALSE(portal.isRunning());
  TEST_ASSERT_EQUAL_INT(1, portal.endings);
}

void test_session_begin_failure_does_not_block_or_schedule_restart() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  FakeClock clock;
  clock.nowMs = 123;
  FakeProvisioningPortal portal;
  portal.failBegin = true;
  ProvisioningSession session(portal, store, clock);

  TEST_ASSERT_FALSE(session.begin("SmartHomeHub-Setup-ABC123"));
  TEST_ASSERT_FALSE(session.active());
  TEST_ASSERT_FALSE(session.restartScheduled());
  TEST_ASSERT_FALSE(session.lastError().empty());
  TEST_ASSERT_EQUAL_INT(1, portal.beginnings);
  TEST_ASSERT_EQUAL_UINT32(123, clock.millis());
  session.poll();  // Not running: must be a harmless immediate return.
  TEST_ASSERT_EQUAL_INT(0, portal.polls);
  TEST_ASSERT_EQUAL_UINT32(123, clock.millis());

  portal.failBegin = false;
  TEST_ASSERT_TRUE(session.begin("SmartHomeHub-Setup-ABC123"));
  TEST_ASSERT_TRUE(session.active());
  TEST_ASSERT_EQUAL_INT(2, portal.beginnings);
  session.poll();
  TEST_ASSERT_EQUAL_INT(1, portal.polls);
}

void test_session_rejects_invalid_or_unpersistable_save_without_restart() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));
  FakeClock clock;
  FakeProvisioningPortal portal;
  ProvisioningSession session(portal, store, clock);
  TEST_ASSERT_TRUE(session.begin("SmartHomeHub-Setup-ABC123"));

  const ProvisioningResponse invalid = session.onSave("wifiSsid=lab");
  TEST_ASSERT_FALSE(invalid.ok);
  TEST_ASSERT_FALSE(invalid.restartScheduled);
  TEST_ASSERT_FALSE(session.restartScheduled());
  TEST_ASSERT_FALSE(session.lastError().empty());
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);

  ProvisioningConfig newConfig = validBaseConfig();
  newConfig.deviceId = "esp32-new";
  Fields fields = validFields();
  setField(fields, "deviceId", newConfig.deviceId);
  nvs.failNextWrites[ProvisioningStore::kStagingKey] = 1;
  const ProvisioningResponse failed = session.onSave(encodeForm(fields));
  TEST_ASSERT_FALSE(failed.ok);
  TEST_ASSERT_FALSE(failed.restartScheduled);
  TEST_ASSERT_FALSE(session.restartScheduled());
  TEST_ASSERT_TRUE(failed.message.find("NVS") != std::string::npos);
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);
  TEST_ASSERT_TRUE(clock.millis() == 0);

  // The failed attempt does not lock the form: a retry with storage available
  // can still save and schedule the restart.
  const ProvisioningResponse retried = session.onSave(encodeForm(fields));
  TEST_ASSERT_TRUE(retried.ok);
  TEST_ASSERT_TRUE(retried.restartScheduled);
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(newConfig, loaded);
}

void test_session_clear_succeeds_or_reports_store_failure_without_restart() {
  FakeNvsStore nvs;
  ProvisioningStore store(nvs);
  const ProvisioningConfig oldConfig = validBaseConfig();
  TEST_ASSERT_TRUE(store.save(oldConfig));
  FakeClock clock;
  clock.nowMs = 0xFFFFFF00U;  // Exercise a wrapping millisecond clock.
  clock.nowUptimeMs = 0xFFFFFFFF00000000ULL;
  FakeProvisioningPortal portal;
  ProvisioningSession session(portal, store, clock);
  TEST_ASSERT_TRUE(session.begin("SmartHomeHub-Setup-ABC123"));

  nvs.silentRemoveOnce[ProvisioningStore::kRecordKey] = 1;
  const ProvisioningResponse failed = session.onClear();
  TEST_ASSERT_FALSE(failed.ok);
  TEST_ASSERT_FALSE(failed.cleared);
  TEST_ASSERT_FALSE(failed.restartScheduled);
  TEST_ASSERT_FALSE(session.restartScheduled());
  TEST_ASSERT_FALSE(session.lastError().empty());
  ProvisioningConfig loaded;
  TEST_ASSERT_TRUE(store.load(loaded));
  assertSameConfig(oldConfig, loaded);

  const ProvisioningResponse cleared = session.onClear();
  TEST_ASSERT_TRUE(cleared.ok);
  TEST_ASSERT_TRUE(cleared.cleared);
  TEST_ASSERT_TRUE(cleared.restartScheduled);
  TEST_ASSERT_TRUE(session.restartScheduled());
  TEST_ASSERT_FALSE(store.load(loaded));
  TEST_ASSERT_FALSE(session.restartDue());  // Now = 0xFFFFFF00, no wrap yet.
  clock.advance(ProvisioningSession::kRestartDelayMs - 1);
  TEST_ASSERT_FALSE(session.restartDue());
  clock.advance(1);
  TEST_ASSERT_TRUE(session.restartDue());
}

// ---- Reconnect scheduling and interface shape ------------------------------

void test_reconnect_scheduler_backoff_jitter_and_cap() {
  ReconnectScheduler scheduler(1000, 60000);
  scheduler.reset(100);
  TEST_ASSERT_EQUAL_UINT32(1000, scheduler.backoffMs());
  TEST_ASSERT_EQUAL_UINT32(100, scheduler.nextAttemptMs());
  TEST_ASSERT_TRUE(scheduler.due(100));
  TEST_ASSERT_FALSE(scheduler.due(99));

  ReconnectPlan plan = scheduler.scheduleAfterFailure(100, 0);
  TEST_ASSERT_EQUAL_UINT32(1000, plan.delayMs);
  TEST_ASSERT_EQUAL_UINT32(0, plan.jitterMs);
  TEST_ASSERT_EQUAL_UINT32(1100, plan.nextAttemptMs);
  TEST_ASSERT_EQUAL_UINT32(2000, plan.nextBackoffMs);
  TEST_ASSERT_FALSE(scheduler.due(1099));
  TEST_ASSERT_TRUE(scheduler.due(1100));

  const std::uint32_t randomValue = 0xFFFFFFFFU;
  const std::uint32_t expectedJitter = randomValue % (2000U / 4U + 1U);
  plan = scheduler.scheduleAfterFailure(1100, randomValue);
  TEST_ASSERT_EQUAL_UINT32(expectedJitter, plan.jitterMs);
  TEST_ASSERT_EQUAL_UINT32(2000 - expectedJitter, plan.delayMs);
  TEST_ASSERT_TRUE(plan.delayMs >= 1500 && plan.delayMs <= 2000);
  TEST_ASSERT_EQUAL_UINT32(1100 + plan.delayMs, plan.nextAttemptMs);
  TEST_ASSERT_EQUAL_UINT32(4000, plan.nextBackoffMs);

  scheduler.reset(0);
  std::uint32_t expectedBase = 1000;
  for (std::uint32_t i = 0; i < 12; ++i) {
    const std::uint32_t jitter = i % (expectedBase / 4 + 1);
    plan = scheduler.scheduleAfterFailure(0, i);
    TEST_ASSERT_EQUAL_UINT32(jitter, plan.jitterMs);
    TEST_ASSERT_EQUAL_UINT32(expectedBase - jitter, plan.delayMs);
    TEST_ASSERT_TRUE(plan.delayMs >= expectedBase - expectedBase / 4);
    TEST_ASSERT_TRUE(plan.delayMs <= expectedBase);
    expectedBase = expectedBase > 60000 / 2 ? 60000 : expectedBase * 2;
    if (expectedBase > 60000) {
      expectedBase = 60000;
    }
    TEST_ASSERT_EQUAL_UINT32(expectedBase, plan.nextBackoffMs);
  }
  TEST_ASSERT_EQUAL_UINT32(60000, scheduler.backoffMs());
  TEST_ASSERT_EQUAL_UINT32(60000, plan.nextBackoffMs);

  ReconnectScheduler clamped(5000, 1000);  // max below initial is clamped up.
  clamped.reset(10);
  plan = clamped.scheduleAfterFailure(10, 0);
  TEST_ASSERT_EQUAL_UINT32(5000, plan.delayMs);
  TEST_ASSERT_EQUAL_UINT32(5000, plan.nextBackoffMs);
}

void test_reconnect_scheduler_link_events_reset_and_wrap_safely() {
  ReconnectScheduler scheduler(1000, 60000);
  scheduler.reset(0);
  ReconnectPlan plan = scheduler.scheduleAfterFailure(0, 0);
  TEST_ASSERT_EQUAL_UINT32(2000, plan.nextBackoffMs);
  scheduler.onSessionEstablished();
  TEST_ASSERT_EQUAL_UINT32(1000, scheduler.backoffMs());
  plan = scheduler.scheduleAfterFailure(0, 0);
  TEST_ASSERT_EQUAL_UINT32(2000, plan.nextBackoffMs);
  scheduler.onLinkLost();
  TEST_ASSERT_EQUAL_UINT32(1000, scheduler.backoffMs());
  scheduler.onLinkUp(5000);
  TEST_ASSERT_EQUAL_UINT32(5000, scheduler.nextAttemptMs());
  TEST_ASSERT_TRUE(scheduler.due(5000));
  TEST_ASSERT_FALSE(scheduler.due(4999));

  ReconnectScheduler wrap(1000, 60000);
  wrap.reset(0xFFFFFF00U);
  TEST_ASSERT_TRUE(wrap.due(0xFFFFFF00U));
  plan = wrap.scheduleAfterFailure(0xFFFFFF00U, 0);
  TEST_ASSERT_EQUAL_UINT32(1000, plan.delayMs);
  TEST_ASSERT_EQUAL_UINT32(0x000002E8U, plan.nextAttemptMs);
  TEST_ASSERT_FALSE(wrap.due(0x000002E7U));
  TEST_ASSERT_TRUE(wrap.due(0x000002E8U));
  wrap.onLinkUp(0xFFFFFFF0U);
  TEST_ASSERT_TRUE(wrap.due(0xFFFFFFF0U));
  TEST_ASSERT_FALSE(wrap.due(0xFFFFFFEFU));
}

void test_ports_are_abstract_and_host_fakes_implement_them() {
  TEST_ASSERT_TRUE(std::is_abstract<IClock>::value);
  TEST_ASSERT_TRUE(std::is_abstract<INvsStore>::value);
  TEST_ASSERT_TRUE(std::is_abstract<IWifiLink>::value);
  TEST_ASSERT_TRUE(std::is_abstract<IMqttTransport>::value);
  TEST_ASSERT_TRUE(std::is_abstract<IWifiProvisioning>::value);
  TEST_ASSERT_TRUE(std::is_abstract<IProvisioningRequestHandler>::value);

  FakeClockPort clock;
  FakeNvsPort nvs;
  FakeWifiLinkPort wifi;
  FakeMqttPort mqtt;
  FakeProvisioningPortal provisioning;
  FakeRequestHandler requestHandler;
  IWifiProvisioning* portalPort = &provisioning;
  TEST_ASSERT_TRUE(portalPort->begin("fake-ap", requestHandler));
  portalPort->end();
  TEST_ASSERT_TRUE(
      (std::is_base_of<IWifiProvisioning, FakeProvisioningPortal>::value));
  TEST_ASSERT_TRUE((std::is_base_of<IMqttTransport, FakeMqttPort>::value));
  TEST_ASSERT_TRUE((std::is_base_of<IWifiLink, FakeWifiLinkPort>::value));
  TEST_ASSERT_TRUE((std::is_base_of<INvsStore, FakeNvsPort>::value));
  TEST_ASSERT_TRUE((std::is_base_of<IClock, FakeClockPort>::value));
  TEST_ASSERT_EQUAL_UINT32(0, clock.millis());
  std::vector<std::uint8_t> empty;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(NvsResult::kNotFound),
                        static_cast<int>(nvs.read("missing", empty)));
  wifi.begin(0);
  const WifiLinkEvents events = wifi.poll(1);
  TEST_ASSERT_FALSE(events.connected);
  TEST_ASSERT_FALSE(events.linkUp);
  TEST_ASSERT_FALSE(mqtt.isConnected());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(IMqttTransport::PollResult::kTimeout),
                        static_cast<int>(mqtt.poll(0)));
}

}  // namespace

void setUp(void) {}

void tearDown(void) {}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_form_parses_required_optional_fields_and_decodes_values);
  RUN_TEST(test_form_defaults_and_optional_empty_values);
  RUN_TEST(test_form_decodes_plus_as_space_and_percent_escapes);
  RUN_TEST(test_form_rejects_malformed_fields_and_duplicates);
  RUN_TEST(test_validation_rejects_bad_hosts_ids_passwords_and_boundaries);
  RUN_TEST(test_record_roundtrip_at_maximum_lengths_and_integrity_checks);
  RUN_TEST(test_store_save_load_clear_roundtrip_and_key_isolation);
  RUN_TEST(test_store_load_handles_missing_corrupt_and_io_error_records);
  RUN_TEST(test_store_staging_write_or_verify_failure_preserves_old_record);
  RUN_TEST(test_store_live_erase_or_erase_verification_failure_preserves_old_record);
  RUN_TEST(test_store_live_write_or_readback_failure_rolls_back_old_record);
  RUN_TEST(test_store_first_save_failure_leaves_no_live_or_staging_record);
  RUN_TEST(test_store_clear_detects_failed_removal_and_cleans_staging);
  RUN_TEST(test_startup_selection_prefers_valid_nvs_then_compiled_defaults);
  RUN_TEST(test_session_poll_is_nonblocking_and_restart_is_delayed_until_due);
  RUN_TEST(test_session_begin_failure_does_not_block_or_schedule_restart);
  RUN_TEST(test_session_rejects_invalid_or_unpersistable_save_without_restart);
  RUN_TEST(test_session_clear_succeeds_or_reports_store_failure_without_restart);
  RUN_TEST(test_reconnect_scheduler_backoff_jitter_and_cap);
  RUN_TEST(test_reconnect_scheduler_link_events_reset_and_wrap_safely);
  RUN_TEST(test_ports_are_abstract_and_host_fakes_implement_them);
  return UNITY_END();
}
