#include "app/ProvisioningConfig.hpp"

#include <cstring>
#include <utility>

#include "app/Protocol.hpp"

namespace app {
namespace {

bool containsControlCharacter(const std::string& value) {
  for (const unsigned char c : value) {
    if (c < 0x20 || c == 0x7F) {
      return true;
    }
  }
  return false;
}

bool isPrintableAscii(const std::string& value) {
  for (const unsigned char c : value) {
    if (c < 0x20 || c > 0x7E) {
      return false;
    }
  }
  return true;
}

bool isHexDigit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

bool isValidIpv4(const std::string& value) {
  std::size_t start = 0;
  std::size_t parts = 0;
  while (start <= value.size()) {
    const std::size_t dot = value.find('.', start);
    const std::size_t end = dot == std::string::npos ? value.size() : dot;
    const std::size_t length = end - start;
    if (length == 0 || length > 3) {
      return false;
    }
    unsigned number = 0;
    for (std::size_t i = start; i < end; ++i) {
      const char c = value[i];
      if (c < '0' || c > '9') {
        return false;
      }
      number = number * 10U + static_cast<unsigned>(c - '0');
    }
    if (number > 255U) {
      return false;
    }
    if (length > 1 && value[start] == '0') {
      return false;
    }
    ++parts;
    if (dot == std::string::npos) {
      break;
    }
    start = dot + 1;
  }
  return parts == 4;
}

bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }
bool isAsciiAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Accepts a bare DNS hostname (letters, digits, hyphen; labels 1..63, total
// <=253, no leading/trailing hyphen, no trailing dot) or a dotted-quad IPv4.
// Scheme separators, ports, paths, whitespace and underscores are rejected.
bool isValidBrokerHostnameOrIpv4(const std::string& value) {
  if (value.empty() || value.size() > kProvisioningBrokerHostMax) {
    return false;
  }
  bool onlyDigitsAndDots = true;
  for (const char c : value) {
    if (!isAsciiDigit(c) && c != '.') {
      onlyDigitsAndDots = false;
      break;
    }
  }
  if (onlyDigitsAndDots) {
    return isValidIpv4(value);
  }

  std::size_t start = 0;
  while (start <= value.size()) {
    const std::size_t dot = value.find('.', start);
    const std::size_t end = dot == std::string::npos ? value.size() : dot;
    const std::size_t length = end - start;
    if (length == 0 || length > 63) {
      return false;
    }
    for (std::size_t i = start; i < end; ++i) {
      const char c = value[i];
      if (!isAsciiAlpha(c) && !isAsciiDigit(c) && c != '-') {
        return false;
      }
    }
    const char first = value[start];
    const char last = value[end - 1];
    if (first == '-' || last == '-') {
      return false;
    }
    if (dot == std::string::npos) {
      break;
    }
    start = dot + 1;
  }
  return true;
}

bool isValidSsid(const std::string& value) {
  return !value.empty() && value.size() <= kProvisioningWifiSsidMax &&
         !containsControlCharacter(value);
}

bool isValidWifiPassword(const std::string& value) {
  if (value.empty()) {
    return true;  // open network, explicitly allowed for local test APs
  }
  if (value.size() == kProvisioningWifiPasswordMax) {
    for (const char c : value) {
      if (!isHexDigit(c)) {
        return false;
      }
    }
    return true;
  }
  return value.size() >= 8 && value.size() <= 63 &&
         isPrintableAscii(value);
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool urlDecode(const std::string& input, std::string& out) {
  out.clear();
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    const char c = input[i];
    if (c == '+') {
      out.push_back(' ');
    } else if (c == '%') {
      if (i + 2 >= input.size()) {
        return false;
      }
      const int high = hexValue(input[i + 1]);
      const int low = hexValue(input[i + 2]);
      if (high < 0 || low < 0) {
        return false;
      }
      out.push_back(static_cast<char>((high << 4) | low));
      i += 2;
    } else {
      out.push_back(c);
    }
  }
  return true;
}

bool parseBrokerPort(const std::string& text, std::uint16_t& out) {
  if (text.empty() || text.size() > 5) {
    return false;
  }
  std::uint32_t value = 0;
  for (const char c : text) {
    if (!isAsciiDigit(c)) {
      return false;
    }
    value = value * 10U + static_cast<std::uint32_t>(c - '0');
    if (value > 65535U) {
      return false;
    }
  }
  if (value == 0) {
    return false;
  }
  out = static_cast<std::uint16_t>(value);
  return true;
}

void putU16(std::uint8_t* destination, std::uint16_t value) {
  destination[0] = static_cast<std::uint8_t>(value & 0xFFU);
  destination[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
}

void putU32(std::uint8_t* destination, std::uint32_t value) {
  destination[0] = static_cast<std::uint8_t>(value & 0xFFU);
  destination[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
  destination[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
  destination[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFU);
}

std::uint16_t getU16(const std::uint8_t* source) {
  return static_cast<std::uint16_t>(source[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(source[1]) << 8);
}

std::uint32_t getU32(const std::uint8_t* source) {
  return static_cast<std::uint32_t>(source[0]) |
         (static_cast<std::uint32_t>(source[1]) << 8) |
         (static_cast<std::uint32_t>(source[2]) << 16) |
         (static_cast<std::uint32_t>(source[3]) << 24);
}

std::uint32_t crc32Ieee(const std::uint8_t* data, std::size_t length) {
  std::uint32_t crc = 0xFFFFFFFFUL;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xEDB88320UL : 0UL);
    }
  }
  return ~crc;
}

enum FormField {
  kWifiSsidField = 0,
  kWifiPasswordField,
  kBrokerHostField,
  kBrokerPortField,
  kBrokerUsernameField,
  kBrokerPasswordField,
  kDeviceIdField,
  kSntpServerField,
  kFormFieldCount,
};

int formFieldForName(const std::string& key) {
  if (key == "wifiSsid") return kWifiSsidField;
  if (key == "wifiPassword") return kWifiPasswordField;
  if (key == "brokerHost") return kBrokerHostField;
  if (key == "brokerPort") return kBrokerPortField;
  if (key == "brokerUsername") return kBrokerUsernameField;
  if (key == "brokerPassword") return kBrokerPasswordField;
  if (key == "deviceId") return kDeviceIdField;
  if (key == "sntpServer") return kSntpServerField;
  return -1;
}

}  // namespace

bool validateProvisioningConfig(const ProvisioningConfig& config,
                                std::string& error) {
  error.clear();
  if (!isValidSsid(config.wifiSsid)) {
    error = "wifiSsid must be 1..32 bytes without control characters";
    return false;
  }
  if (!isValidWifiPassword(config.wifiPassword)) {
    error =
        "wifiPassword must be empty (open), 8..63 printable ASCII characters, "
        "or exactly 64 hex characters";
    return false;
  }
  if (!isValidBrokerHostnameOrIpv4(config.brokerHost)) {
    error =
        "brokerHost must be a bare hostname or IPv4 address (no scheme, port, "
        "path or whitespace)";
    return false;
  }
  if (config.brokerPort == 0) {
    error = "brokerPort must be 1..65535";
    return false;
  }
  if (config.brokerUsername.size() > kProvisioningBrokerUserMax ||
      containsControlCharacter(config.brokerUsername)) {
    error = "brokerUsername must be at most 128 bytes without control characters";
    return false;
  }
  if (config.brokerPassword.size() > kProvisioningBrokerPasswordMax ||
      containsControlCharacter(config.brokerPassword)) {
    error =
        "brokerPassword must be at most 128 bytes without control characters";
    return false;
  }
  if (config.deviceId.size() > kProvisioningDeviceIdMax ||
      containsControlCharacter(config.deviceId) ||
      !isValidDeviceId(config.deviceId.c_str())) {
    error =
        "deviceId must be 3..32 lowercase letters/digits/hyphens, starting "
        "with a letter or digit";
    return false;
  }
  if (config.sntpServer.empty() ||
      config.sntpServer.size() > kProvisioningSntpServerMax ||
      !isValidBrokerHostnameOrIpv4(config.sntpServer)) {
    error = "sntpServer must be a bare hostname or IPv4 address";
    return false;
  }
  return true;
}

bool parseProvisioningForm(const std::string& body, ProvisioningConfig& out,
                           std::string& error) {
  error.clear();
  if (body.empty()) {
    error = "form body is empty";
    return false;
  }
  if (body.size() > kProvisioningFormMaxBytes) {
    error = "form body is too large";
    return false;
  }

  ProvisioningConfig parsed;
  parsed.sntpServer = kDefaultProvisioningSntpServer;
  bool seen[kFormFieldCount] = {};
  std::string portText;

  std::size_t position = 0;
  while (position < body.size()) {
    const std::size_t ampersand = body.find('&', position);
    const std::size_t end =
        ampersand == std::string::npos ? body.size() : ampersand;
    if (end == position) {
      error = "form contains an empty field";
      return false;
    }
    const std::size_t equals = body.find('=', position);
    if (equals == std::string::npos || equals >= end) {
      error = "form field must be key=value";
      return false;
    }
    std::string key;
    std::string value;
    if (!urlDecode(body.substr(position, equals - position), key) ||
        !urlDecode(body.substr(equals + 1, end - equals - 1), value)) {
      error = "form field has invalid percent encoding";
      return false;
    }
    const int field = formFieldForName(key);
    if (field < 0) {
      error = "form contains an unknown field";
      return false;
    }
    if (seen[field]) {
      error = "form contains a duplicate field";
      return false;
    }
    seen[field] = true;

    switch (field) {
      case kWifiSsidField:
        parsed.wifiSsid = value;
        break;
      case kWifiPasswordField:
        parsed.wifiPassword = value;
        break;
      case kBrokerHostField:
        parsed.brokerHost = value;
        break;
      case kBrokerPortField:
        portText = value;
        break;
      case kBrokerUsernameField:
        parsed.brokerUsername = value;
        break;
      case kBrokerPasswordField:
        parsed.brokerPassword = value;
        break;
      case kDeviceIdField:
        parsed.deviceId = value;
        break;
      case kSntpServerField:
        // An empty/omitted SNTP field means the built-in public pool.
        if (!value.empty()) {
          parsed.sntpServer = value;
        }
        break;
      default:
        break;
    }
    if (ampersand == std::string::npos) {
      break;
    }
    position = end + 1;
    if (position == body.size()) {
      error = "form contains an empty field";
      return false;
    }
  }

  if (!seen[kWifiSsidField] || !seen[kBrokerHostField] ||
      !seen[kBrokerPortField] || !seen[kDeviceIdField]) {
    error = "form is missing a required field";
    return false;
  }
  if (!parseBrokerPort(portText, parsed.brokerPort)) {
    error = "brokerPort must be an integer in 1..65535";
    return false;
  }
  if (!validateProvisioningConfig(parsed, error)) {
    return false;
  }
  out = std::move(parsed);
  return true;
}

bool serializeProvisioningRecord(const ProvisioningConfig& config,
                                 std::vector<std::uint8_t>& out,
                                 std::string& error) {
  error.clear();
  if (!validateProvisioningConfig(config, error)) {
    return false;
  }
  const std::string* fields[] = {
      &config.wifiSsid,      &config.wifiPassword, &config.brokerHost,
      &config.brokerUsername, &config.brokerPassword, &config.deviceId,
      &config.sntpServer,
  };
  std::size_t payloadLength = 0;
  for (const std::string* field : fields) {
    payloadLength += field->size();
  }

  std::vector<std::uint8_t> record(kProvisioningRecordHeaderBytes +
                                   payloadLength);
  putU32(record.data() + 0, kProvisioningRecordMagic);
  putU16(record.data() + 4, kProvisioningRecordLayout);
  putU16(record.data() + 6, 0);  // flags
  putU16(record.data() + 8, config.brokerPort);
  putU16(record.data() + 10, static_cast<std::uint16_t>(fields[0]->size()));
  putU16(record.data() + 12, static_cast<std::uint16_t>(fields[1]->size()));
  putU16(record.data() + 14, static_cast<std::uint16_t>(fields[2]->size()));
  putU16(record.data() + 16, static_cast<std::uint16_t>(fields[3]->size()));
  putU16(record.data() + 18, static_cast<std::uint16_t>(fields[4]->size()));
  putU16(record.data() + 20, static_cast<std::uint16_t>(fields[5]->size()));
  putU16(record.data() + 22, static_cast<std::uint16_t>(fields[6]->size()));
  putU16(record.data() + 24, static_cast<std::uint16_t>(payloadLength));
  putU16(record.data() + 26, 0);  // reserved
  putU32(record.data() + 28, crc32Ieee(record.data(), 28));

  std::size_t cursor = kProvisioningRecordHeaderBytes;
  for (const std::string* field : fields) {
    if (!field->empty()) {
      std::memcpy(record.data() + cursor, field->data(), field->size());
    }
    cursor += field->size();
  }
  putU32(record.data() + 32,
         crc32Ieee(record.data() + kProvisioningRecordHeaderBytes,
                   payloadLength));
  out = std::move(record);
  return true;
}

bool deserializeProvisioningRecord(const std::uint8_t* data,
                                   std::size_t length,
                                   ProvisioningConfig& out, std::string& error) {
  error.clear();
  if (data == nullptr || length < kProvisioningRecordHeaderBytes) {
    error = "provisioning record is truncated";
    return false;
  }
  if (length > kProvisioningRecordMaxBytes) {
    error = "provisioning record is too large";
    return false;
  }
  if (getU32(data + 0) != kProvisioningRecordMagic) {
    error = "provisioning record has an unknown magic";
    return false;
  }
  if (getU16(data + 4) != kProvisioningRecordLayout) {
    error = "provisioning record layout is unsupported";
    return false;
  }
  if (getU16(data + 6) != 0 || getU16(data + 26) != 0) {
    error = "provisioning record reserved fields are not zero";
    return false;
  }
  if (getU32(data + 28) != crc32Ieee(data, 28)) {
    error = "provisioning record header checksum mismatch";
    return false;
  }
  const std::size_t payloadLength = getU16(data + 24);
  if (payloadLength != length - kProvisioningRecordHeaderBytes) {
    error = "provisioning record length mismatch";
    return false;
  }
  const std::size_t limits[] = {
      kProvisioningWifiSsidMax,       kProvisioningWifiPasswordMax,
      kProvisioningBrokerHostMax,     kProvisioningBrokerUserMax,
      kProvisioningBrokerPasswordMax, kProvisioningDeviceIdMax,
      kProvisioningSntpServerMax,
  };
  std::size_t fieldLengths[7] = {};
  std::size_t sum = 0;
  for (std::size_t i = 0; i < 7; ++i) {
    fieldLengths[i] = getU16(data + 10 + i * 2);
    if (fieldLengths[i] > limits[i]) {
      error = "provisioning record field length exceeds its limit";
      return false;
    }
    sum += fieldLengths[i];
  }
  if (sum != payloadLength) {
    error = "provisioning record field lengths do not match payload";
    return false;
  }
  if (getU32(data + 32) !=
      crc32Ieee(data + kProvisioningRecordHeaderBytes, payloadLength)) {
    error = "provisioning record payload checksum mismatch";
    return false;
  }

  const std::uint8_t* payload = data + kProvisioningRecordHeaderBytes;
  auto take = [&payload](std::size_t size) {
    std::string value(reinterpret_cast<const char*>(payload), size);
    payload += size;
    return value;
  };
  ProvisioningConfig candidate;
  candidate.wifiSsid = take(fieldLengths[0]);
  candidate.wifiPassword = take(fieldLengths[1]);
  candidate.brokerHost = take(fieldLengths[2]);
  candidate.brokerUsername = take(fieldLengths[3]);
  candidate.brokerPassword = take(fieldLengths[4]);
  candidate.deviceId = take(fieldLengths[5]);
  candidate.sntpServer = take(fieldLengths[6]);
  candidate.brokerPort = getU16(data + 8);
  if (!validateProvisioningConfig(candidate, error)) {
    return false;
  }
  out = std::move(candidate);
  return true;
}

bool deserializeProvisioningRecord(const std::vector<std::uint8_t>& data,
                                   ProvisioningConfig& out, std::string& error) {
  return deserializeProvisioningRecord(data.data(), data.size(), out, error);
}

}  // namespace app
