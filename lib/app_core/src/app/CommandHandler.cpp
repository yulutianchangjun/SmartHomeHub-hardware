#include "app/CommandHandler.hpp"

#include <ArduinoJson.h>

#include <cstring>
#include <initializer_list>
#include <unordered_set>

namespace app {
namespace {

bool hasOnlyKeys(JsonObject object, std::initializer_list<const char*> allowed) {
  for (JsonPair pair : object) {
    const char* key = pair.key().c_str();
    bool found = false;
    for (const char* candidate : allowed) {
      if (std::strcmp(key, candidate) == 0) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

bool readString(JsonVariant value, std::string& out) {
  if (!value.is<const char*>()) {
    return false;
  }
  const char* text = value.as<const char*>();
  if (text == nullptr) {
    return false;
  }
  out.assign(text);
  return true;
}

// is<int64_t>() only succeeds for JSON integer variants (not floating point
// or boolean variants); keep the boolean guard explicit for clarity.
bool readInt64(JsonVariant value, int64_t& out) {
  if (!value.is<int64_t>() || value.is<bool>()) {
    return false;
  }
  out = value.as<int64_t>();
  return true;
}

bool readBool(JsonVariant value, bool& out) {
  if (!value.is<bool>()) {
    return false;
  }
  out = value.as<bool>();
  return true;
}

bool isJsonWhitespace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

void skipJsonWhitespace(const std::string& text, std::size_t& pos) {
  while (pos < text.size() && isJsonWhitespace(text[pos])) {
    ++pos;
  }
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool readHex4(const std::string& text, std::size_t& pos, uint32_t& out) {
  if (pos + 4 > text.size()) return false;
  out = 0;
  for (int n = 0; n < 4; ++n) {
    const int digit = hexDigit(text[pos++]);
    if (digit < 0) return false;
    out = (out << 4) | static_cast<uint32_t>(digit);
  }
  return true;
}

void appendUtf8CodePoint(uint32_t codePoint, std::string& out) {
  if (codePoint <= 0x7F) {
    out.push_back(static_cast<char>(codePoint));
  } else if (codePoint <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
    out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  } else if (codePoint <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
    out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
    out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
  }
}

// Decode a JSON string token. When `decoded` is null the token is only
// validated and skipped. Escape decoding matters so that two spellings such as
// "value" and "v\u0061lue" are recognised as the same object member.
bool parseJsonStringToken(const std::string& text, std::size_t& pos, std::string* decoded) {
  if (pos >= text.size() || text[pos] != '"') return false;
  ++pos;
  if (decoded != nullptr) decoded->clear();
  while (pos < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[pos++]);
    if (c == '"') return true;
    if (c == '\\') {
      if (pos >= text.size()) return false;
      const char escaped = text[pos++];
      char plain = '\0';
      switch (escaped) {
        case '"':
        case '\\':
        case '/':
          plain = escaped;
          break;
        case 'b':
          plain = '\b';
          break;
        case 'f':
          plain = '\f';
          break;
        case 'n':
          plain = '\n';
          break;
        case 'r':
          plain = '\r';
          break;
        case 't':
          plain = '\t';
          break;
        case 'u': {
          uint32_t codePoint = 0;
          if (!readHex4(text, pos, codePoint)) return false;
          if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
            if (pos + 2 > text.size() || text[pos] != '\\' || text[pos + 1] != 'u') {
              return false;
            }
            pos += 2;
            uint32_t low = 0;
            if (!readHex4(text, pos, low) || low < 0xDC00 || low > 0xDFFF) return false;
            codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
          } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
            return false;
          }
          if (decoded != nullptr) appendUtf8CodePoint(codePoint, *decoded);
          continue;
        }
        default:
          return false;
      }
      if (decoded != nullptr) decoded->push_back(plain);
    } else if (c < 0x20) {
      return false;
    } else if (decoded != nullptr) {
      decoded->push_back(static_cast<char>(c));
    }
  }
  return false;
}

bool checkJsonValue(const std::string& text, std::size_t& pos, bool& duplicate);

bool checkJsonObject(const std::string& text, std::size_t& pos, bool& duplicate) {
  ++pos;  // '{'
  skipJsonWhitespace(text, pos);
  if (pos < text.size() && text[pos] == '}') {
    ++pos;
    return true;
  }
  std::unordered_set<std::string> keys;
  while (pos < text.size()) {
    skipJsonWhitespace(text, pos);
    std::string key;
    if (!parseJsonStringToken(text, pos, &key)) return false;
    if (!keys.insert(key).second) {
      duplicate = true;
      return true;
    }
    skipJsonWhitespace(text, pos);
    if (pos >= text.size() || text[pos] != ':') return false;
    ++pos;
    if (!checkJsonValue(text, pos, duplicate)) return false;
    if (duplicate) return true;
    skipJsonWhitespace(text, pos);
    if (pos >= text.size()) return false;
    if (text[pos] == ',') {
      ++pos;
      continue;
    }
    if (text[pos] == '}') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool checkJsonArray(const std::string& text, std::size_t& pos, bool& duplicate) {
  ++pos;  // '['
  skipJsonWhitespace(text, pos);
  if (pos < text.size() && text[pos] == ']') {
    ++pos;
    return true;
  }
  while (pos < text.size()) {
    if (!checkJsonValue(text, pos, duplicate)) return false;
    if (duplicate) return true;
    skipJsonWhitespace(text, pos);
    if (pos >= text.size()) return false;
    if (text[pos] == ',') {
      ++pos;
      continue;
    }
    if (text[pos] == ']') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool checkJsonValue(const std::string& text, std::size_t& pos, bool& duplicate) {
  skipJsonWhitespace(text, pos);
  if (pos >= text.size()) return false;
  if (text[pos] == '{') return checkJsonObject(text, pos, duplicate);
  if (text[pos] == '[') return checkJsonArray(text, pos, duplicate);
  if (text[pos] == '"') return parseJsonStringToken(text, pos, nullptr);
  // Primitive: the payload has already passed deserializeJson(), so consume
  // the literal and leave exact syntax validation to ArduinoJson.
  const std::size_t start = pos;
  while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']' &&
         !isJsonWhitespace(text[pos])) {
    ++pos;
  }
  return pos > start;
}

// ArduinoJson collapses duplicate object members while parsing, which would
// make {"value":true,"value":false} indistinguishable from a single-member
// object. Scan the raw document as well so ambiguous members are rejected.
bool hasDuplicateJsonKeys(const std::string& text) {
  std::size_t pos = 0;
  bool duplicate = false;
  checkJsonValue(text, pos, duplicate);
  return duplicate;
}

}  // namespace

CommandCheck checkCommandPayload(const std::string& payload, int64_t nowMs) {
  CommandCheck check;

  if (payload.size() > kMaxPayloadBytes) {
    check.diagnostic = "payload exceeds 4096 bytes";
    return check;
  }

  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload);
  if (error) {
    check.diagnostic = "invalid JSON";
    return check;
  }
  if (!doc.is<JsonObject>()) {
    check.diagnostic = "JSON root is not an object";
    return check;
  }

  JsonObject root = doc.as<JsonObject>();
  if (!hasOnlyKeys(root, {"schemaVersion", "messageId", "correlationId", "timestamp",
                          "source", "type", "data"})) {
    check.diagnostic = "unknown envelope property";
    return check;
  }

  std::string schemaVersion;
  std::string messageId;
  std::string correlationId;
  std::string source;
  std::string type;
  int64_t timestamp = 0;

  if (!readString(root["schemaVersion"], schemaVersion) || schemaVersion != kSchemaVersion) {
    check.diagnostic = "unsupported or missing schemaVersion";
    return check;
  }
  if (!readString(root["messageId"], messageId) || !isProtocolId(messageId)) {
    check.diagnostic = "invalid or missing messageId";
    return check;
  }
  if (!readString(root["correlationId"], correlationId) || !isProtocolId(correlationId)) {
    check.diagnostic = "invalid or missing correlationId";
    return check;
  }
  if (!readInt64(root["timestamp"], timestamp) || timestamp < kMinEpochMs) {
    check.diagnostic = "invalid or missing timestamp";
    return check;
  }
  if (!readString(root["source"], source) || source != "backend") {
    check.diagnostic = "source is not backend";
    return check;
  }
  if (!readString(root["type"], type) || type != "command") {
    check.diagnostic = "type is not command";
    return check;
  }

  // From here on the envelope can be correlated safely, so command-data
  // failures are answered with a rejected command_ack.
  check.messageId = messageId;
  check.commandId = correlationId;

  if (hasDuplicateJsonKeys(payload)) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "duplicate JSON object member";
    return check;
  }
  if (!root["data"].is<JsonObject>()) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "data is missing or not an object";
    return check;
  }
  JsonObject data = root["data"].as<JsonObject>();
  if (!hasOnlyKeys(data, {"component", "action", "params", "expiresAt"})) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "unknown command data property";
    return check;
  }

  std::string component;
  std::string action;
  int64_t expiresAt = 0;
  if (!readString(data["component"], component) || !readString(data["action"], action)) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "component/action missing or not a string";
    return check;
  }
  if (!data["params"].is<JsonObject>()) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "params is missing or not an object";
    return check;
  }
  if (!readInt64(data["expiresAt"], expiresAt) || expiresAt < kMinEpochMs) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "expiresAt is missing or not an epoch-ms integer";
    return check;
  }

  // Only one command is remotely controllable in this Phase 2 firmware. Other
  // protocol-defined commands and all invented/unknown combinations are
  // answered as unsupported; no state is changed for them.
  if (component != "fan" || action != "setPower") {
    check.kind = CommandKind::Unsupported;
    check.diagnostic = "unsupported component/action";
    return check;
  }

  JsonObject params = data["params"].as<JsonObject>();
  if (!hasOnlyKeys(params, {"value"}) || params.size() != 1) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "fan.setPower params must contain only boolean value";
    return check;
  }
  bool value = false;
  if (!readBool(params["value"], value)) {
    check.kind = CommandKind::ParamsInvalid;
    check.diagnostic = "fan.setPower params.value must be a boolean";
    return check;
  }

  // now == expiresAt is expired. This check intentionally comes after the
  // whitelist and strict params validation.
  if (nowMs >= expiresAt) {
    check.kind = CommandKind::Expired;
    check.diagnostic = "command expired before execution";
    return check;
  }

  check.kind = CommandKind::FanSetPower;
  check.targetPower = value;
  check.diagnostic.clear();
  return check;
}

CommandHandler::CommandHandler(DeviceState& state, IdFactory newMessageId)
    : state_(state), newMessageId_(std::move(newMessageId)) {}

std::string CommandHandler::nextId() { return newMessageId_(); }

const CommandHandler::Entry* CommandHandler::findMessageId(
    const std::string& messageId) const {
  for (auto it = recent_.rbegin(); it != recent_.rend(); ++it) {
    if (it->messageId == messageId) {
      return &(*it);
    }
  }
  return nullptr;
}

const CommandHandler::Entry* CommandHandler::findSuccessfulCommandId(
    const std::string& commandId) const {
  for (auto it = recent_.rbegin(); it != recent_.rend(); ++it) {
    if (it->commandId == commandId && it->success) {
      return &(*it);
    }
  }
  return nullptr;
}

CommandHandler::Entry* CommandHandler::findPendingEntry() {
  for (auto it = recent_.rbegin(); it != recent_.rend(); ++it) {
    if (it->messageId == pendingMessageId_) {
      return &(*it);
    }
  }
  return nullptr;
}

void CommandHandler::remember(const Entry& entry) {
  if (recent_.size() >= kRecentCapacity) {
    recent_.pop_front();
  }
  recent_.push_back(entry);
}

CommandHandler::Batch CommandHandler::onCommand(const std::string& payload,
                                                 int64_t nowMs) {
  Batch batch;
  if (pending_) {
    // The main loop is single-threaded and never feeds a second command while
    // a GPIO write is pending. Treat a violation as ignorable, not executable.
    return batch;
  }

  // Validation includes the expiry decision for fresh commands. Dedup/cache
  // lookups below take precedence, so an accepted command that is retried
  // after its deadline still gets its cached result rather than COMMAND_EXPIRED.
  const CommandCheck check = checkCommandPayload(payload, nowMs);
  if (check.kind == CommandKind::Ignore) {
    return batch;
  }

  // 1) Exact inbound messageId was already handled: resend cached replies
  // with their original outbound messageIds; never drive the GPIO again.
  if (const Entry* previous = findMessageId(check.messageId)) {
    batch.replies.push_back({PublishChannel::CommandAck, previous->ackJson});
    if (!previous->resultJson.empty()) {
      batch.replies.push_back({PublishChannel::CommandResult, previous->resultJson});
    }
    return batch;
  }

  // 2) Same commandId (correlationId) with a new messageId after success:
  // replay a freshly-enveloped success result and a current complete state
  // snapshot, without re-driving the fan.
  if (const Entry* success = findSuccessfulCommandId(check.commandId)) {
    Entry replay;
    replay.messageId = check.messageId;
    replay.commandId = check.commandId;
    replay.success = true;
    replay.reportedPower = success->reportedPower;
    replay.ackJson = buildCommandAckAcceptedJson(nextId(), check.commandId, nowMs);
    replay.resultJson = buildCommandResultSuccessJson(
        nextId(), check.commandId, nowMs, success->reportedPower);
    batch.replies.push_back({PublishChannel::CommandAck, replay.ackJson});
    batch.replies.push_back({PublishChannel::CommandResult, replay.resultJson});
    batch.replies.push_back(
        {PublishChannel::State, buildStateJson(nextId(), nowMs, state_)});
    remember(replay);
    return batch;
  }

  // 3) Fresh rejection: ACK accepted=false with a stable code, no result and
  // no state change.
  if (check.kind == CommandKind::Unsupported ||
      check.kind == CommandKind::ParamsInvalid ||
      check.kind == CommandKind::Expired) {
    std::string code;
    std::string reason;
    switch (check.kind) {
      case CommandKind::Unsupported:
        code = "COMMAND_UNSUPPORTED";
        reason = "Unsupported command; this firmware only implements fan.setPower";
        break;
      case CommandKind::ParamsInvalid:
        code = "COMMAND_PARAMS_INVALID";
        reason = "Invalid fan.setPower command data or params";
        break;
      case CommandKind::Expired:
        code = "COMMAND_EXPIRED";
        reason = "Command expired before execution";
        break;
      default:
        break;
    }
    Entry rejected;
    rejected.messageId = check.messageId;
    rejected.commandId = check.commandId;
    rejected.ackJson = buildCommandAckRejectedJson(
        nextId(), check.commandId, nowMs, code, reason);
    batch.replies.push_back({PublishChannel::CommandAck, rejected.ackJson});
    remember(rejected);
    return batch;
  }

  // 4) Valid new fan.setPower: ACK accepted stage=received must be published
  // before execution. completeFanExecution() builds result (+ state).
  Entry entry;
  entry.messageId = check.messageId;
  entry.commandId = check.commandId;
  entry.reportedPower = check.targetPower;
  entry.ackJson = buildCommandAckAcceptedJson(nextId(), check.commandId, nowMs);
  remember(entry);

  pending_ = true;
  pendingPower_ = check.targetPower;
  pendingMessageId_ = check.messageId;
  pendingCommandId_ = check.commandId;

  batch.replies.push_back({PublishChannel::CommandAck, entry.ackJson});
  batch.executeFan = true;
  batch.fanPower = check.targetPower;
  return batch;
}

void CommandHandler::abortPending() {
  if (!pending_) {
    return;
  }
  for (auto it = recent_.begin(); it != recent_.end(); ++it) {
    if (it->messageId == pendingMessageId_) {
      recent_.erase(it);
      break;
    }
  }
  pending_ = false;
  pendingPower_ = false;
  pendingMessageId_.clear();
  pendingCommandId_.clear();
}

CommandHandler::Batch CommandHandler::completeFanExecution(bool gpioOk, int64_t nowMs) {
  Batch batch;
  if (!pending_) {
    return batch;
  }
  Entry* entry = findPendingEntry();
  if (entry == nullptr) {
    pending_ = false;
    return batch;
  }

  if (gpioOk) {
    state_.fanPower = pendingPower_;
    entry->success = true;
    entry->reportedPower = pendingPower_;
    entry->resultJson = buildCommandResultSuccessJson(
        nextId(), pendingCommandId_, nowMs, pendingPower_);
    batch.replies.push_back({PublishChannel::CommandResult, entry->resultJson});
    // User requirement: every successfully executed fan.setPower is followed
    // by a complete retained state snapshot, even when power did not change.
    batch.replies.push_back(
        {PublishChannel::State, buildStateJson(nextId(), nowMs, state_)});
  } else {
    entry->success = false;
    entry->resultJson = buildCommandResultFailureJson(
        nextId(), pendingCommandId_, nowMs, "COMMAND_EXECUTION_FAILED",
        "Fan GPIO write failed");
    batch.replies.push_back({PublishChannel::CommandResult, entry->resultJson});
  }

  pending_ = false;
  pendingPower_ = false;
  pendingMessageId_.clear();
  pendingCommandId_.clear();
  return batch;
}

}  // namespace app
