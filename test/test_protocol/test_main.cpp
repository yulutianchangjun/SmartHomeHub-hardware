#include <unity.h>

#include <ArduinoJson.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/CommandHandler.hpp"
#include "app/Protocol.hpp"

namespace {

constexpr int64_t kNow = 1797865800000LL;        // 2026-12-21T...Z, before expiry
constexpr int64_t kExpiresAt = 1797865830000LL;  // +30 s

void recordSchemaSample(const char* schema, const std::string& payload) {
  static bool opened = false;
  static std::ofstream stream;
  if (!opened) {
    std::error_code error;
    std::filesystem::create_directories(".pio/schema-validation", error);
    stream.open(".pio/schema-validation/messages.jsonl", std::ios::out | std::ios::trunc);
    if (stream) {
      std::printf("[schema samples] %s\n",
                  std::filesystem::absolute(".pio/schema-validation/messages.jsonl")
                      .string()
                      .c_str());
    }
    opened = true;
  }
  if (stream) {
    stream << "{\"schema\":\"" << schema << "\",\"payload\":" << payload << "}\n";
    stream.flush();
  }
}

JsonDocument parse(const std::string& json) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, json);
  TEST_ASSERT_FALSE_MESSAGE(error, error.c_str());
  TEST_ASSERT_TRUE(doc.is<JsonObject>());
  return doc;
}

std::string outId(int number) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "out-%08d", number);
  return std::string(buffer);
}

std::string inboundId(int number) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "in-%08d", number);
  return std::string(buffer);
}

std::string commandId(int number) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "cmd-%08d", number);
  return std::string(buffer);
}

std::string canonicalCommand(const std::string& message_id, const std::string& correlation_id,
                             const std::string& params = "{\"value\":true}",
                             int64_t expires_at = kExpiresAt,
                             const std::string& component = "fan",
                             const std::string& action = "setPower") {
  return "{\"schemaVersion\":\"1.0\",\"messageId\":\"" + message_id +
         "\",\"correlationId\":\"" + correlation_id +
         "\",\"timestamp\":1797865800000,\"source\":\"backend\",\"type\":\"command\","
         "\"data\":{\"component\":\"" +
         component + "\",\"action\":\"" + action + "\",\"params\":" + params +
         ",\"expiresAt\":" + std::to_string(expires_at) + "}}";
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
  const std::size_t position = text.find(from);
  TEST_ASSERT_TRUE_MESSAGE(position != std::string::npos, from.c_str());
  text.replace(position, from.size(), to);
  return text;
}

struct Harness {
  app::DeviceState state;
  int next_id = 0;
  app::CommandHandler handler;

  Harness() : handler(state, [this]() { return outId(++next_id); }) {}
};

void assertFullDefaultState(JsonObject data, bool expected_fan_power) {
  TEST_ASSERT_EQUAL_UINT(5, data.size());
  TEST_ASSERT_TRUE(data["fan"].is<JsonObject>());
  TEST_ASSERT_EQUAL(expected_fan_power ? true : false, data["fan"]["power"].as<bool>());
  TEST_ASSERT_EQUAL_UINT(1, data["fan"].as<JsonObject>().size());

  JsonObject light = data["ambient_light"].as<JsonObject>();
  TEST_ASSERT_TRUE(light["power"].is<bool>());
  TEST_ASSERT_FALSE(light["power"].as<bool>());
  TEST_ASSERT_EQUAL(100, light["brightness"].as<int>());
  TEST_ASSERT_EQUAL(255, light["color"]["r"].as<int>());
  TEST_ASSERT_EQUAL(255, light["color"]["g"].as<int>());
  TEST_ASSERT_EQUAL(255, light["color"]["b"].as<int>());

  TEST_ASSERT_TRUE(data["buzzer"].is<JsonObject>());
  TEST_ASSERT_FALSE(data["buzzer"]["power"].as<bool>());
  TEST_ASSERT_EQUAL_UINT(1, data["buzzer"].as<JsonObject>().size());

  TEST_ASSERT_TRUE(data["display"].is<JsonObject>());
  TEST_ASSERT_TRUE(data["display"]["power"].as<bool>());
  TEST_ASSERT_EQUAL_UINT(1, data["display"].as<JsonObject>().size());

  TEST_ASSERT_EQUAL_STRING("automatic", data["mode"].as<const char*>());
}

void assertEnvelope(JsonObject root, const char* type, const std::string& message_id) {
  TEST_ASSERT_EQUAL_STRING("1.0", root["schemaVersion"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(message_id.c_str(), root["messageId"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("esp32", root["source"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(type, root["type"].as<const char*>());
  TEST_ASSERT_EQUAL(kNow, root["timestamp"].as<int64_t>());
  TEST_ASSERT_TRUE(app::isProtocolId(root["messageId"].as<const char*>()));
}

void assertKind(app::CommandKind expected, const app::CommandCheck& check) {
  TEST_ASSERT_EQUAL_INT(static_cast<int>(expected), static_cast<int>(check.kind));
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_topics_and_uuid_helpers() {
  app::Topics topics("esp32-main");
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main", topics.prefix().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/command", topics.command().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/command/ack", topics.commandAck().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/command/result",
                           topics.commandResult().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/state", topics.state().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/event", topics.event().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/availability",
                           topics.availability().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/config", topics.config().c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/automation",
                           topics.automation().c_str());
  TEST_ASSERT_EQUAL_STRING("device-esp32-main", topics.clientId().c_str());

  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/command/ack",
                           topics.topicFor(app::PublishChannel::CommandAck).c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/command/result",
                           topics.topicFor(app::PublishChannel::CommandResult).c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/state",
                           topics.topicFor(app::PublishChannel::State).c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/availability",
                           topics.topicFor(app::PublishChannel::Availability).c_str());
  TEST_ASSERT_EQUAL_STRING("smarthome/v1/devices/esp32-main/event",
                           topics.topicFor(app::PublishChannel::Event).c_str());

  TEST_ASSERT_TRUE(app::isRetainedChannel(app::PublishChannel::State));
  TEST_ASSERT_TRUE(app::isRetainedChannel(app::PublishChannel::Availability));
  TEST_ASSERT_FALSE(app::isRetainedChannel(app::PublishChannel::CommandAck));
  TEST_ASSERT_FALSE(app::isRetainedChannel(app::PublishChannel::CommandResult));
  TEST_ASSERT_FALSE(app::isRetainedChannel(app::PublishChannel::Event));

  TEST_ASSERT_TRUE(app::isValidDeviceId("esp32-main"));
  TEST_ASSERT_FALSE(app::isValidDeviceId("ESP32"));
  TEST_ASSERT_FALSE(app::isValidDeviceId("a"));
  TEST_ASSERT_FALSE(app::isValidDeviceId("bad/id"));

  TEST_ASSERT_TRUE(app::isProtocolId("esp32-12345678-1234-4234-8234-123456789abc"));
  TEST_ASSERT_TRUE(app::isProtocolId("12345678"));
  TEST_ASSERT_FALSE(app::isProtocolId("short"));
  TEST_ASSERT_FALSE(app::isProtocolId("bad id with spaces"));

  const std::uint8_t raw[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  const std::string uuid = app::formatUuidV4(raw);
  TEST_ASSERT_EQUAL_STRING("00112233-4455-4677-8899-aabbccddeeff", uuid.c_str());
  TEST_ASSERT_EQUAL_UINT(36, uuid.size());
  TEST_ASSERT_TRUE(app::isProtocolId("esp32-" + uuid));
}

void test_full_default_state_snapshot() {
  app::DeviceState state;
  const std::string payload = app::buildStateJson("out-state-0001", kNow, state);
  JsonDocument doc = parse(payload);
  JsonObject root = doc.as<JsonObject>();
  assertEnvelope(root, "state", "out-state-0001");
  TEST_ASSERT_EQUAL_STRING("esp32", root["source"].as<const char*>());
  assertFullDefaultState(root["data"].as<JsonObject>(), false);
  recordSchemaSample("state", payload);
}

void test_availability_lwt_and_online_snapshots() {
  const std::string lwt = app::buildAvailabilityJson("out-lwt-0001", kNow, false, "lwt");
  JsonDocument lwt_doc = parse(lwt);
  assertEnvelope(lwt_doc.as<JsonObject>(), "availability", "out-lwt-0001");
  TEST_ASSERT_FALSE(lwt_doc["data"]["online"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("lwt", lwt_doc["data"]["reason"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT(2, lwt_doc["data"].as<JsonObject>().size());
  recordSchemaSample("availability", lwt);

  const std::string online = app::buildAvailabilityJson("out-boot-0001", kNow, true, "boot");
  JsonDocument online_doc = parse(online);
  assertEnvelope(online_doc.as<JsonObject>(), "availability", "out-boot-0001");
  TEST_ASSERT_TRUE(online_doc["data"]["online"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("boot", online_doc["data"]["reason"].as<const char*>());
  recordSchemaSample("availability", online);

  const std::string reconnect =
      app::buildAvailabilityJson("out-reconnect-0001", kNow, true, "reconnect");
  JsonDocument reconnect_doc = parse(reconnect);
  TEST_ASSERT_EQUAL_STRING("reconnect", reconnect_doc["data"]["reason"].as<const char*>());
}

void test_ack_accepted_and_rejected_shapes() {
  const std::string accepted =
      app::buildCommandAckAcceptedJson("out-ack-0001", "cmd-00000001", kNow);
  JsonDocument accepted_doc = parse(accepted);
  JsonObject accepted_root = accepted_doc.as<JsonObject>();
  assertEnvelope(accepted_root, "command_ack", "out-ack-0001");
  TEST_ASSERT_EQUAL_STRING("cmd-00000001", accepted_root["correlationId"].as<const char*>());
  TEST_ASSERT_TRUE(accepted_root["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("received", accepted_root["data"]["stage"].as<const char*>());
  TEST_ASSERT_TRUE(accepted_root["data"]["reason"].isNull());
  TEST_ASSERT_TRUE(accepted_root["data"]["code"].isNull());
  TEST_ASSERT_TRUE(accepted_root["data"]["commandId"].isNull());
  recordSchemaSample("command_ack", accepted);

  const std::string rejected = app::buildCommandAckRejectedJson(
      "out-ack-0002", "cmd-00000002", kNow, "COMMAND_EXPIRED", "Command expired before execution");
  JsonDocument rejected_doc = parse(rejected);
  JsonObject rejected_root = rejected_doc.as<JsonObject>();
  assertEnvelope(rejected_root, "command_ack", "out-ack-0002");
  TEST_ASSERT_EQUAL_STRING("cmd-00000002", rejected_root["correlationId"].as<const char*>());
  TEST_ASSERT_FALSE(rejected_root["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXPIRED", rejected_root["data"]["code"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("received", rejected_root["data"]["stage"].as<const char*>());
  TEST_ASSERT_FALSE(rejected_root["data"]["reason"].isNull());
  TEST_ASSERT_TRUE(rejected_root["data"]["reason"].as<const char*>() != nullptr);
  recordSchemaSample("command_ack", rejected);
}

void test_result_success_failure_and_event_shapes() {
  const std::string success =
      app::buildCommandResultSuccessJson("out-result-0001", "cmd-00000003", kNow, true);
  JsonDocument success_doc = parse(success);
  JsonObject success_root = success_doc.as<JsonObject>();
  assertEnvelope(success_root, "command_result", "out-result-0001");
  TEST_ASSERT_EQUAL_STRING("cmd-00000003", success_root["correlationId"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("fan", success_root["data"]["component"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("setPower", success_root["data"]["action"].as<const char*>());
  TEST_ASSERT_TRUE(success_root["data"]["success"].as<bool>());
  TEST_ASSERT_TRUE(success_root["data"]["state"]["power"].as<bool>());
  TEST_ASSERT_EQUAL_UINT(1, success_root["data"]["state"].as<JsonObject>().size());
  TEST_ASSERT_TRUE(success_root["data"]["error"].isNull());
  recordSchemaSample("command_result", success);

  const std::string failure = app::buildCommandResultFailureJson(
      "out-result-0002", "cmd-00000004", kNow, "COMMAND_EXECUTION_FAILED", "Fan GPIO write failed");
  JsonDocument failure_doc = parse(failure);
  JsonObject failure_root = failure_doc.as<JsonObject>();
  assertEnvelope(failure_root, "command_result", "out-result-0002");
  TEST_ASSERT_FALSE(failure_root["data"]["success"].as<bool>());
  TEST_ASSERT_TRUE(failure_root["data"]["state"].isNull());
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED",
                           failure_root["data"]["error"]["code"].as<const char*>());
  TEST_ASSERT_TRUE(failure_root["data"]["error"]["message"].as<const char*>() != nullptr);
  recordSchemaSample("command_result", failure);

  const std::string heartbeat = app::buildHeartbeatJson("out-hb-0001", kNow, 123456789ULL);
  JsonDocument hb_doc = parse(heartbeat);
  assertEnvelope(hb_doc.as<JsonObject>(), "event", "out-hb-0001");
  TEST_ASSERT_EQUAL_STRING("heartbeat", hb_doc["data"]["eventType"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("INFO", hb_doc["data"]["severity"].as<const char*>());
  TEST_ASSERT_EQUAL_UINT64(123456789ULL, hb_doc["data"]["uptimeMs"].as<uint64_t>());
  recordSchemaSample("event", heartbeat);

  const std::string boot = app::buildDeviceBootJson(
      "out-boot-0002", kNow, "12345678-1234-4234-8234-123456789abc", "0.2.0-p2");
  JsonDocument boot_doc = parse(boot);
  assertEnvelope(boot_doc.as<JsonObject>(), "event", "out-boot-0002");
  TEST_ASSERT_EQUAL_STRING("device_boot", boot_doc["data"]["eventType"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("INFO", boot_doc["data"]["severity"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("12345678-1234-4234-8234-123456789abc",
                           boot_doc["data"]["bootId"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("0.2.0-p2", boot_doc["data"]["firmwareVersion"].as<const char*>());
  recordSchemaSample("event", boot);
}

void test_valid_fan_commands_and_expiry_boundary() {
  app::CommandCheck check = app::checkCommandPayload(
      canonicalCommand(inboundId(1), commandId(1), "{\"value\":true}"), kNow);
  assertKind(app::CommandKind::FanSetPower, check);
  TEST_ASSERT_TRUE(check.targetPower);
  TEST_ASSERT_EQUAL_STRING(inboundId(1).c_str(), check.messageId.c_str());
  TEST_ASSERT_EQUAL_STRING(commandId(1).c_str(), check.commandId.c_str());

  check = app::checkCommandPayload(
      canonicalCommand(inboundId(2), commandId(2), "{\"value\":false}"), kNow);
  assertKind(app::CommandKind::FanSetPower, check);
  TEST_ASSERT_FALSE(check.targetPower);

  const std::string valid = canonicalCommand(inboundId(3), commandId(3));
  assertKind(app::CommandKind::FanSetPower, app::checkCommandPayload(valid, kExpiresAt - 1));
  assertKind(app::CommandKind::Expired, app::checkCommandPayload(valid, kExpiresAt));
  assertKind(app::CommandKind::Expired, app::checkCommandPayload(valid, kExpiresAt + 1));
}

void test_other_or_malformed_commands() {
  // The other protocol-defined commands are well-formed but unsupported here.
  assertKind(app::CommandKind::Unsupported,
             app::checkCommandPayload(canonicalCommand(inboundId(10), commandId(10),
                                                       "{\"value\":true}", kExpiresAt,
                                                       "ambient_light", "setPower"),
                                      kNow));
  assertKind(app::CommandKind::Unsupported,
             app::checkCommandPayload(canonicalCommand(inboundId(11), commandId(11),
                                                       "{\"value\":true}", kExpiresAt,
                                                       "buzzer", "setPower"),
                                      kNow));
  assertKind(app::CommandKind::Unsupported,
             app::checkCommandPayload(canonicalCommand(inboundId(12), commandId(12),
                                                       "{\"value\":\"manual\"}", kExpiresAt,
                                                       "device", "setMode"),
                                      kNow));
  assertKind(app::CommandKind::Unsupported,
             app::checkCommandPayload(canonicalCommand(inboundId(13), commandId(13),
                                                       "{\"value\":true}", kExpiresAt, "fan",
                                                       "setBrightness"),
                                      kNow));
  assertKind(app::CommandKind::Unsupported,
             app::checkCommandPayload(canonicalCommand(inboundId(14), commandId(14),
                                                       "{\"value\":true}", kExpiresAt, "fan",
                                                       "explode"),
                                      kNow));

  // Strict params: exactly {"value": <bool>} and nothing else.
  const char* invalid_params[] = {
      "{}", "{\"value\":true,\"extra\":1}", "{\"value\":1}", "{\"value\":0}",
      "{\"value\":\"true\"}", "{\"value\":null}", "{\"value\":[true]}", "{\"other\":true}",
      "{\"value\":true,\"value\":false}", "true", "[]", "null"};
  for (const char* params : invalid_params) {
    const std::string payload = canonicalCommand(inboundId(20), commandId(20), params);
    assertKind(app::CommandKind::ParamsInvalid, app::checkCommandPayload(payload, kNow));
  }

  // Invalid command data is still correlatable by envelope ids -> NACK rather
  // than Ignore.
  const std::string base = canonicalCommand(inboundId(30), commandId(30));
  std::vector<std::string> correlatable_invalid;
  correlatable_invalid.push_back(replaced(base, ",\"expiresAt\":1797865830000", ""));
  correlatable_invalid.push_back(replaced(base, "1797865830000", "\"1797865830000\""));
  correlatable_invalid.push_back(replaced(base, "1797865830000", "1797865830000.5"));
  correlatable_invalid.push_back(replaced(base, "1797865830000", "946684799999"));
  correlatable_invalid.push_back(replaced(base, "\"params\":{\"value\":true},", ""));
  correlatable_invalid.push_back(replaced(base, "{\"value\":true}", "\"true\""));
  correlatable_invalid.push_back(replaced(base, "\"params\":{\"value\":true}",
                                          "\"params\":{\"value\":true},\"extra\":1"));
  for (const std::string& payload : correlatable_invalid) {
    const app::CommandCheck check = app::checkCommandPayload(payload, kNow);
    assertKind(app::CommandKind::ParamsInvalid, check);
    TEST_ASSERT_EQUAL_STRING(inboundId(30).c_str(), check.messageId.c_str());
    TEST_ASSERT_EQUAL_STRING(commandId(30).c_str(), check.commandId.c_str());
  }

  // Envelope-level failures are not safe to correlate, so Ignore (no reply).
  std::vector<std::string> envelope_invalid;
  envelope_invalid.push_back(replaced(base, "\"schemaVersion\":\"1.0\"", "\"schemaVersion\":\"2.0\""));
  envelope_invalid.push_back(replaced(base, "\"source\":\"backend\"", "\"source\":\"esp32\""));
  envelope_invalid.push_back(replaced(base, "\"type\":\"command\"", "\"type\":\"state\""));
  envelope_invalid.push_back(replaced(base, ",\"correlationId\":\"cmd-00000030\"", ""));
  envelope_invalid.push_back(replaced(base, "\"correlationId\":\"cmd-00000030\"", "\"correlationId\":\"bad id\""));
  envelope_invalid.push_back(replaced(base, ",\"timestamp\":1797865800000", ""));
  envelope_invalid.push_back(replaced(base, "1797865800000", "946684799999"));
  envelope_invalid.push_back(replaced(base, "1797865800000", "1797865800000.0"));
  envelope_invalid.push_back(replaced(base, "\"messageId\":\"in-00000030\"", "\"messageId\":\"short\""));
  envelope_invalid.push_back(replaced(base, "\"messageId\":\"in-00000030\"", "\"messageId\":\"bad id 00000030\""));
  envelope_invalid.push_back(replaced(base, "\"type\":\"command\"", "\"type\":\"command\",\"extra\":true"));
  envelope_invalid.push_back("not json");
  envelope_invalid.push_back("[]");
  envelope_invalid.push_back("null");
  envelope_invalid.push_back("{");
  envelope_invalid.push_back(std::string(4097, ' '));
  std::string oversized = base;
  oversized.append(4097 - oversized.size() > 0 ? 4097 - oversized.size() : 0, ' ');
  envelope_invalid.push_back(oversized);
  for (const std::string& payload : envelope_invalid) {
    const app::CommandCheck check = app::checkCommandPayload(payload, kNow);
    assertKind(app::CommandKind::Ignore, check);
    TEST_ASSERT_TRUE(check.messageId.empty());
  }
}

void test_handler_ack_then_result_then_full_state() {
  Harness h;
  const std::string command = canonicalCommand(inboundId(1), commandId(1), "{\"value\":true}");
  app::CommandHandler::Batch ack = h.handler.onCommand(command, kNow);
  TEST_ASSERT_TRUE(ack.executeFan);
  TEST_ASSERT_TRUE(ack.fanPower);
  TEST_ASSERT_EQUAL_UINT(1, ack.replies.size());
  TEST_ASSERT_EQUAL(app::PublishChannel::CommandAck, ack.replies[0].channel);
  TEST_ASSERT_TRUE(h.handler.hasPendingExecution());
  TEST_ASSERT_FALSE(h.state.fanPower);  // NOT changed before ACK is handed off

  JsonDocument ack_doc = parse(ack.replies[0].payload);
  TEST_ASSERT_EQUAL_STRING("command_ack", ack_doc["type"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("esp32", ack_doc["source"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(commandId(1).c_str(), ack_doc["correlationId"].as<const char*>());
  TEST_ASSERT_TRUE(ack_doc["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("received", ack_doc["data"]["stage"].as<const char*>());
  recordSchemaSample("command_ack", ack.replies[0].payload);

  const std::string ack_id = ack_doc["messageId"].as<const char*>();
  app::CommandHandler::Batch completion = h.handler.completeFanExecution(true, kNow + 25);
  TEST_ASSERT_FALSE(h.handler.hasPendingExecution());
  TEST_ASSERT_TRUE(h.state.fanPower);
  TEST_ASSERT_EQUAL_UINT(2, completion.replies.size());
  TEST_ASSERT_EQUAL(app::PublishChannel::CommandResult, completion.replies[0].channel);
  TEST_ASSERT_EQUAL(app::PublishChannel::State, completion.replies[1].channel);

  JsonDocument result_doc = parse(completion.replies[0].payload);
  TEST_ASSERT_EQUAL_STRING("command_result", result_doc["type"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING(commandId(1).c_str(), result_doc["correlationId"].as<const char*>());
  TEST_ASSERT_TRUE(result_doc["data"]["success"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("fan", result_doc["data"]["component"].as<const char*>());
  TEST_ASSERT_EQUAL_STRING("setPower", result_doc["data"]["action"].as<const char*>());
  TEST_ASSERT_TRUE(result_doc["data"]["state"]["power"].as<bool>());
  TEST_ASSERT_TRUE(result_doc["data"]["error"].isNull());
  TEST_ASSERT_EQUAL_UINT(1, result_doc["data"]["state"].as<JsonObject>().size());
  recordSchemaSample("command_result", completion.replies[0].payload);

  JsonDocument state_doc = parse(completion.replies[1].payload);
  TEST_ASSERT_EQUAL_STRING("state", state_doc["type"].as<const char*>());
  assertFullDefaultState(state_doc["data"].as<JsonObject>(), true);
  recordSchemaSample("state", completion.replies[1].payload);

  // All four emitted messageIds are fresh, valid protocol ids and none equals
  // the inbound command's messageId.
  std::vector<std::string> ids = {
      ack_id, result_doc["messageId"].as<const char*>(), state_doc["messageId"].as<const char*>()};
  for (std::size_t i = 0; i < ids.size(); ++i) {
    TEST_ASSERT_TRUE(app::isProtocolId(ids[i]));
    TEST_ASSERT_TRUE(ids[i] != inboundId(1));
    for (std::size_t j = i + 1; j < ids.size(); ++j) {
      TEST_ASSERT_TRUE(ids[i] != ids[j]);
    }
  }
}

void test_success_with_unchanged_power_still_sends_state() {
  Harness h;
  const std::string command = canonicalCommand(inboundId(2), commandId(2), "{\"value\":false}");
  app::CommandHandler::Batch ack = h.handler.onCommand(command, kNow);
  TEST_ASSERT_TRUE(ack.executeFan);
  TEST_ASSERT_FALSE(ack.fanPower);
  app::CommandHandler::Batch completion = h.handler.completeFanExecution(true, kNow + 5);
  TEST_ASSERT_EQUAL_UINT(2, completion.replies.size());
  TEST_ASSERT_EQUAL(app::PublishChannel::State, completion.replies[1].channel);
  JsonDocument state_doc = parse(completion.replies[1].payload);
  assertFullDefaultState(state_doc["data"].as<JsonObject>(), false);
}

void test_duplicate_message_id_replays_cached_replies_without_execution() {
  Harness h;
  const std::string command = canonicalCommand(inboundId(3), commandId(3));
  app::CommandHandler::Batch first = h.handler.onCommand(command, kNow);
  TEST_ASSERT_TRUE(first.executeFan);
  app::CommandHandler::Batch first_completion = h.handler.completeFanExecution(true, kNow + 1);
  TEST_ASSERT_EQUAL_UINT(2, first_completion.replies.size());

  const int ids_after_first = h.next_id;
  const app::DeviceState state_after_first = h.state;

  // Retried after expiry, same messageId -> cached ACK/Result wins, no execute.
  app::CommandHandler::Batch duplicate = h.handler.onCommand(command, kExpiresAt + 5000);
  TEST_ASSERT_FALSE(duplicate.executeFan);
  TEST_ASSERT_EQUAL_UINT(2, duplicate.replies.size());
  TEST_ASSERT_EQUAL_STRING(first.replies[0].payload.c_str(),
                           duplicate.replies[0].payload.c_str());
  TEST_ASSERT_EQUAL_STRING(first_completion.replies[0].payload.c_str(),
                           duplicate.replies[1].payload.c_str());
  TEST_ASSERT_EQUAL_INT(ids_after_first, h.next_id);
  TEST_ASSERT_EQUAL_UINT(1, h.handler.recentCount());
  TEST_ASSERT_EQUAL(state_after_first.fanPower, h.state.fanPower);
}

void test_same_command_id_new_message_id_after_success_replays() {
  Harness h;
  const std::string first_command = canonicalCommand(inboundId(4), commandId(4));
  app::CommandHandler::Batch first = h.handler.onCommand(first_command, kNow);
  TEST_ASSERT_TRUE(first.executeFan);
  app::CommandHandler::Batch completion = h.handler.completeFanExecution(true, kNow + 1);
  TEST_ASSERT_EQUAL_UINT(2, completion.replies.size());

  const std::string second_command = canonicalCommand(inboundId(5), commandId(4));
  app::CommandHandler::Batch replay = h.handler.onCommand(second_command, kNow + 100);
  TEST_ASSERT_FALSE(replay.executeFan);
  TEST_ASSERT_EQUAL_UINT(3, replay.replies.size());
  TEST_ASSERT_EQUAL(app::PublishChannel::CommandAck, replay.replies[0].channel);
  TEST_ASSERT_EQUAL(app::PublishChannel::CommandResult, replay.replies[1].channel);
  TEST_ASSERT_EQUAL(app::PublishChannel::State, replay.replies[2].channel);

  JsonDocument ack_doc = parse(replay.replies[0].payload);
  TEST_ASSERT_EQUAL_STRING(outId(1).c_str(),
                           parse(first.replies[0].payload)["messageId"].as<const char*>());
  TEST_ASSERT_TRUE(ack_doc["messageId"].as<const char*>() != nullptr);
  TEST_ASSERT_EQUAL_STRING("received", ack_doc["data"]["stage"].as<const char*>());
  TEST_ASSERT_TRUE(ack_doc["data"]["accepted"].as<bool>());
  TEST_ASSERT_TRUE(std::string(ack_doc["messageId"].as<const char*>()) !=
                   std::string(parse(first.replies[0].payload)["messageId"].as<const char*>()));

  JsonDocument result_doc = parse(replay.replies[1].payload);
  TEST_ASSERT_EQUAL_STRING(commandId(4).c_str(), result_doc["correlationId"].as<const char*>());
  TEST_ASSERT_TRUE(result_doc["data"]["success"].as<bool>());
  TEST_ASSERT_TRUE(result_doc["data"]["state"]["power"].as<bool>());
  TEST_ASSERT_TRUE(std::string(result_doc["messageId"].as<const char*>()) !=
                   std::string(parse(completion.replies[0].payload)["messageId"].as<const char*>()));
  TEST_ASSERT_EQUAL_UINT(2, h.handler.recentCount());

  // Retried again after expiry with yet another messageId: a previously
  // successful commandId still replays rather than executing.
  app::CommandHandler::Batch late_replay =
      h.handler.onCommand(canonicalCommand(inboundId(6), commandId(4)), kExpiresAt + 1);
  TEST_ASSERT_FALSE(late_replay.executeFan);
  TEST_ASSERT_EQUAL_UINT(3, late_replay.replies.size());
}

void test_rejections_change_nothing_and_use_expected_codes() {
  Harness h;
  const app::DeviceState before = h.state;

  app::CommandHandler::Batch invalid = h.handler.onCommand(
      canonicalCommand(inboundId(6), commandId(6), "{\"value\":\"true\"}"), kNow);
  TEST_ASSERT_FALSE(invalid.executeFan);
  TEST_ASSERT_EQUAL_UINT(1, invalid.replies.size());
  JsonDocument invalid_doc = parse(invalid.replies[0].payload);
  TEST_ASSERT_EQUAL_STRING("command_ack", invalid_doc["type"].as<const char*>());
  TEST_ASSERT_FALSE(invalid_doc["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("COMMAND_PARAMS_INVALID", invalid_doc["data"]["code"].as<const char*>());
  recordSchemaSample("command_ack", invalid.replies[0].payload);

  app::CommandHandler::Batch unsupported = h.handler.onCommand(
      canonicalCommand(inboundId(7), commandId(7), "{\"value\":true}", kExpiresAt,
                       "ambient_light", "setPower"),
      kNow);
  TEST_ASSERT_FALSE(unsupported.executeFan);
  TEST_ASSERT_EQUAL_UINT(1, unsupported.replies.size());
  JsonDocument unsupported_doc = parse(unsupported.replies[0].payload);
  TEST_ASSERT_FALSE(unsupported_doc["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("COMMAND_UNSUPPORTED", unsupported_doc["data"]["code"].as<const char*>());
  recordSchemaSample("command_ack", unsupported.replies[0].payload);

  app::CommandHandler::Batch expired = h.handler.onCommand(
      canonicalCommand(inboundId(8), commandId(8)), kExpiresAt);
  TEST_ASSERT_FALSE(expired.executeFan);
  TEST_ASSERT_EQUAL_UINT(1, expired.replies.size());
  JsonDocument expired_doc = parse(expired.replies[0].payload);
  TEST_ASSERT_FALSE(expired_doc["data"]["accepted"].as<bool>());
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXPIRED", expired_doc["data"]["code"].as<const char*>());
  recordSchemaSample("command_ack", expired.replies[0].payload);

  // Malformed envelope: cannot correlate, no reply, no execution.
  app::CommandHandler::Batch ignored = h.handler.onCommand("{\"bad\":true}", kNow);
  TEST_ASSERT_FALSE(ignored.executeFan);
  TEST_ASSERT_TRUE(ignored.replies.empty());
  TEST_ASSERT_EQUAL_UINT(3, h.handler.recentCount());
  TEST_ASSERT_FALSE(h.handler.hasPendingExecution());
  TEST_ASSERT_EQUAL(before.fanPower, h.state.fanPower);
  TEST_ASSERT_EQUAL(before.ambientPower, h.state.ambientPower);
  TEST_ASSERT_EQUAL(before.buzzerPower, h.state.buzzerPower);
  TEST_ASSERT_EQUAL(before.displayPower, h.state.displayPower);
  TEST_ASSERT_EQUAL_STRING(before.mode.c_str(), h.state.mode.c_str());
}

void test_gpio_failure_keeps_state_and_reports_failure() {
  Harness h;
  h.state.fanPower = true;
  app::CommandHandler::Batch ack =
      h.handler.onCommand(canonicalCommand(inboundId(9), commandId(9), "{\"value\":false}"), kNow);
  TEST_ASSERT_TRUE(ack.executeFan);
  TEST_ASSERT_FALSE(ack.fanPower);
  app::CommandHandler::Batch completion = h.handler.completeFanExecution(false, kNow + 10);
  TEST_ASSERT_EQUAL_UINT(1, completion.replies.size());
  TEST_ASSERT_EQUAL(app::PublishChannel::CommandResult, completion.replies[0].channel);
  TEST_ASSERT_TRUE(h.state.fanPower);  // state only follows a successful GPIO write
  JsonDocument result_doc = parse(completion.replies[0].payload);
  TEST_ASSERT_FALSE(result_doc["data"]["success"].as<bool>());
  TEST_ASSERT_TRUE(result_doc["data"]["state"].isNull());
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED",
                           result_doc["data"]["error"]["code"].as<const char*>());
  recordSchemaSample("command_result", completion.replies[0].payload);

  // Failure is not cached as a success: a fresh messageId with the same
  // commandId can be attempted again.
  app::CommandHandler::Batch retry = h.handler.onCommand(
      canonicalCommand(inboundId(10), commandId(9), "{\"value\":false}"), kNow + 20);
  TEST_ASSERT_TRUE(retry.executeFan);
  TEST_ASSERT_FALSE(retry.fanPower);
  app::CommandHandler::Batch completed = h.handler.completeFanExecution(true, kNow + 30);
  TEST_ASSERT_EQUAL_UINT(2, completed.replies.size());
  TEST_ASSERT_FALSE(h.state.fanPower);
}

void test_abort_pending_prevents_execution_and_allows_fresh_retry() {
  Harness h;
  const std::string command = canonicalCommand(inboundId(11), commandId(11));
  app::CommandHandler::Batch ack = h.handler.onCommand(command, kNow);
  TEST_ASSERT_TRUE(ack.executeFan);
  TEST_ASSERT_TRUE(h.handler.hasPendingExecution());
  h.handler.abortPending();
  TEST_ASSERT_FALSE(h.handler.hasPendingExecution());
  TEST_ASSERT_TRUE(h.handler.completeFanExecution(true, kNow + 1).replies.empty());
  TEST_ASSERT_FALSE(h.state.fanPower);
  TEST_ASSERT_EQUAL_UINT(0, h.handler.recentCount());

  app::CommandHandler::Batch retry = h.handler.onCommand(command, kNow + 2);
  TEST_ASSERT_TRUE(retry.executeFan);
  TEST_ASSERT_TRUE(h.handler.hasPendingExecution());
  app::CommandHandler::Batch completion = h.handler.completeFanExecution(true, kNow + 3);
  TEST_ASSERT_EQUAL_UINT(2, completion.replies.size());
  TEST_ASSERT_TRUE(h.state.fanPower);
}

void test_recent_cache_is_bounded_to_32() {
  Harness h;
  std::vector<std::string> commands;
  for (int i = 0; i < 33; ++i) {
    commands.push_back(canonicalCommand(inboundId(100 + i), commandId(100 + i)));
  }

  // First command executes successfully; the next 32 are valid new commands
  // but we only check their ACK construction by using an unsupported command
  // (cheaper, and every reject is also cached).
  app::CommandHandler::Batch first_ack = h.handler.onCommand(commands[0], kNow);
  TEST_ASSERT_TRUE(first_ack.executeFan);
  h.handler.completeFanExecution(true, kNow + 1);

  const std::string first_acked_payload = first_ack.replies[0].payload;
  for (int i = 1; i < 33; ++i) {
    const std::string rejected = canonicalCommand(inboundId(100 + i), commandId(100 + i),
                                                  "{\"value\":true}", kExpiresAt, "buzzer",
                                                  "setPower");
    app::CommandHandler::Batch batch = h.handler.onCommand(rejected, kNow + 2);
    TEST_ASSERT_FALSE(batch.executeFan);
    TEST_ASSERT_EQUAL_UINT(1, batch.replies.size());
    const unsigned int expected_count = static_cast<unsigned int>((i + 1) < 32 ? (i + 1) : 32);
    TEST_ASSERT_EQUAL_UINT(expected_count, static_cast<unsigned int>(h.handler.recentCount()));
  }

  // The dedupe cache is bounded at 32 entries. Once the first messageId has
  // been evicted it is indistinguishable from a new command, so the same
  // idempotent fan.setPower payload gets a fresh ACK and is executed again.
  // (This is why callers rely on a short retry window within the cache.)
  app::CommandHandler::Batch evicted = h.handler.onCommand(commands[0], kNow + 3);
  TEST_ASSERT_TRUE(evicted.executeFan);
  TEST_ASSERT_EQUAL_UINT(1, evicted.replies.size());
  JsonDocument evicted_doc = parse(evicted.replies[0].payload);
  TEST_ASSERT_EQUAL_STRING("command_ack", evicted_doc["type"].as<const char*>());
  TEST_ASSERT_TRUE(std::string(evicted_doc["messageId"].as<const char*>()) !=
                    std::string(parse(first_acked_payload)["messageId"].as<const char*>()));
  TEST_ASSERT_EQUAL_UINT(32, h.handler.recentCount());
  app::CommandHandler::Batch evicted_completion =
      h.handler.completeFanExecution(true, kNow + 4);
  TEST_ASSERT_EQUAL_UINT(2, evicted_completion.replies.size());
  TEST_ASSERT_TRUE(h.state.fanPower);
}

int main(int /*argc*/, char** /*argv*/) {
  UNITY_BEGIN();
  RUN_TEST(test_topics_and_uuid_helpers);
  RUN_TEST(test_full_default_state_snapshot);
  RUN_TEST(test_availability_lwt_and_online_snapshots);
  RUN_TEST(test_ack_accepted_and_rejected_shapes);
  RUN_TEST(test_result_success_failure_and_event_shapes);
  RUN_TEST(test_valid_fan_commands_and_expiry_boundary);
  RUN_TEST(test_other_or_malformed_commands);
  RUN_TEST(test_handler_ack_then_result_then_full_state);
  RUN_TEST(test_success_with_unchanged_power_still_sends_state);
  RUN_TEST(test_duplicate_message_id_replays_cached_replies_without_execution);
  RUN_TEST(test_same_command_id_new_message_id_after_success_replays);
  RUN_TEST(test_rejections_change_nothing_and_use_expected_codes);
  RUN_TEST(test_gpio_failure_keeps_state_and_reports_failure);
  RUN_TEST(test_abort_pending_prevents_execution_and_allows_fresh_retry);
  RUN_TEST(test_recent_cache_is_bounded_to_32);
  return UNITY_END();
}
