#include <unity.h>

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/Automation.hpp"
#include "app/Protocol.hpp"

using namespace app;

namespace {

const char* const kRule1 = "a0000000-0000-4000-8000-000000000001";
const char* const kRule2 = "a0000000-0000-4000-8000-000000000002";
const char* const kMessage1 = "31000000-0000-4000-8000-000000000004";
const char* const kMessage2 = "31000000-0000-4000-8000-000000000005";

std::string numberLiteral(double value) {
  char buffer[48];
  std::snprintf(buffer, sizeof(buffer), "%.17g", value);
  return std::string(buffer);
}

std::string fanAction(bool value) {
  return std::string("{\"component\":\"fan\",\"action\":\"setPower\","
                     "\"params\":{\"value\":") +
         (value ? "true" : "false") + "}}";
}

std::string powerAction(const char* component, bool value) {
  return std::string("{\"component\":\"") + component +
         "\",\"action\":\"setPower\",\"params\":{\"value\":" +
         (value ? "true" : "false") + "}}";
}

std::string brightnessAction(int value) {
  return "{\"component\":\"ambient_light\",\"action\":\"setBrightness\","
         "\"params\":{\"value\":" +
         std::to_string(value) + "}}";
}

std::string colorAction(int red, int green, int blue) {
  return "{\"component\":\"ambient_light\",\"action\":\"setColor\","
         "\"params\":{\"value\":{\"r\":" +
         std::to_string(red) + ",\"g\":" + std::to_string(green) +
         ",\"b\":" + std::to_string(blue) + "}}}";
}

std::string numericRule(const std::string& id, const char* metric,
                        const char* op, double value,
                        double hysteresis = -1.0, int cooldown = -1,
                        bool includeFalse = true, int priority = 10,
                        bool onTrueValue = true, int version = 1,
                        const std::string& onTrueOverride = "") {
  std::string condition = std::string("{\"operator\":\"") + op +
                          "\",\"value\":" + numberLiteral(value);
  if (hysteresis >= 0.0) {
    condition += ",\"hysteresis\":" + numberLiteral(hysteresis);
  }
  condition += "}";

  std::string rule = "{\"ruleId\":\"" + id + "\",\"name\":\"Test rule\"," +
                     std::string("\"version\":") + std::to_string(version) +
                     ",\"priority\":" + std::to_string(priority) +
                     ",\"trigger\":{\"metric\":\"" + metric +
                     "\"},\"condition\":" + condition + ",\"onTrue\":";
  if (onTrueOverride.empty()) {
    rule += "[" + fanAction(onTrueValue) + "]";
  } else {
    rule += onTrueOverride;
  }
  if (includeFalse) {
    rule += ",\"onFalse\":[" + fanAction(false) + "]";
  }
  if (cooldown >= 0) {
    rule += ",\"cooldownMs\":" + std::to_string(cooldown);
  }
  rule += "}";
  return rule;
}

std::string presenceRule(const std::string& id, const char* op, bool value,
                         bool includeHysteresis = false, int cooldown = -1,
                         bool includeFalse = true, int priority = 10) {
  std::string rule = "{\"ruleId\":\"" + id +
                     "\",\"name\":\"Presence rule\",\"version\":1,"
                     "\"priority\":" +
                     std::to_string(priority) +
                     ",\"trigger\":{\"metric\":\"presence\"},"
                     "\"condition\":{\"operator\":\"" +
                     std::string(op) + "\",\"value\":" +
                     (value ? "true" : "false");
  if (includeHysteresis) {
    rule += ",\"hysteresis\":0";
  }
  rule += "},\"onTrue\":[" + fanAction(true) + "]";
  if (includeFalse) {
    rule += ",\"onFalse\":[" + fanAction(false) + "]";
  }
  if (cooldown >= 0) {
    rule += ",\"cooldownMs\":" + std::to_string(cooldown);
  }
  rule += "}";
  return rule;
}

std::string automationEnvelope(std::int64_t version,
                               const std::string& rules,
                               const std::string& messageId = kMessage1) {
  return "{\"schemaVersion\":\"1.0\",\"messageId\":\"" + messageId +
         "\",\"timestamp\":1797865796000,\"source\":\"backend\","
         "\"type\":\"automation\",\"data\":{\"automationVersion\":" +
         std::to_string(version) + ",\"rules\":[" + rules + "]}}";
}

struct PersistSpy {
  int calls = 0;
  bool result = true;
  AutomationSnapshot last;
  std::string payload;

  bool operator()(const AutomationSnapshot& snapshot,
                  const std::string& rawPayload) {
    ++calls;
    last = snapshot;
    payload = rawPayload;
    return result;
  }
};

AutomationActionResult succeed(const AutomationAction&) {
  AutomationActionResult result;
  result.success = true;
  return result;
}

SensorSnapshot sampleNumber(Metric metric, double value) {
  SensorSnapshot snapshot = makeInvalidSnapshot();
  setNumberReading(snapshot, metric, value);
  return snapshot;
}

SensorSnapshot samplePresence(bool value) {
  SensorSnapshot snapshot = makeInvalidSnapshot();
  setPresenceReading(snapshot, value);
  return snapshot;
}

AutomationSnapshot parseValid(const std::string& payload,
                              const AutomationCapabilities& capabilities) {
  AutomationSnapshot snapshot;
  std::string error;
  const bool parsed =
      parseAutomationPayload(payload, capabilities, snapshot, error);
  TEST_ASSERT_TRUE_MESSAGE(parsed, error.c_str());
  return snapshot;
}

bool rejectsPayload(const std::string& payload,
                    const AutomationCapabilities& capabilities) {
  AutomationSnapshot snapshot;
  std::string error;
  return !parseAutomationPayload(payload, capabilities, snapshot, error);
}

std::string lineFor(const char* schema, const std::string& payload) {
  return std::string("{\"schema\":\"") + schema + "\",\"payload\":" +
         payload + "}";
}

void ensureSchemaSamples() {
  static bool written = false;
  if (written) {
    return;
  }
  written = true;
  std::filesystem::create_directories(".pio/schema-validation");
  std::ofstream out(".pio/schema-validation/phase4.jsonl",
                    std::ios::out | std::ios::trunc);
  TEST_ASSERT_TRUE(out.good());

  const std::string validWithRule = automationEnvelope(
      4, numericRule(kRule1, "temperature", "gt", 30.0, 1.0, 5000, true,
                     100, true, 2));
  out << lineFor("automation", validWithRule) << "\n";

  out << lineFor(
             "event",
             buildAutomationAppliedJson(kMessage2, kMessage1, 1797865796100,
                                        4, true))
      << "\n";
  out << lineFor(
             "event",
             buildAutomationAppliedJson(
                 "24000000-0000-4000-8000-000000000007", kMessage1,
                 1797865796200, 5, false, "Invalid automation snapshot"))
      << "\n";
  out << lineFor(
             "event",
             buildAutomationExecutedJson(
                 "24000000-0000-4000-8000-000000000006", 1797865850000,
                 kRule1, 2, AutomationEdge::Activated, true))
      << "\n";
  out << lineFor(
             "event",
             buildAutomationExecutedJson(
                 "24000000-0000-4000-8000-000000000008", 1797865850100,
                 kRule1, 2, AutomationEdge::Deactivated, false,
                 "COMMAND_EXECUTION_FAILED", "Fan GPIO write failed"))
      << "\n";
  out.flush();
  TEST_ASSERT_TRUE(out.good());
}

void numericSequence(const char* op, double threshold, double hysteresis,
                     const double* values, const int* expectedEdges,
                     std::size_t count) {
  AutomationSnapshot snapshot;
  std::string error;
  const bool parsed = parseAutomationPayload(
      automationEnvelope(1, numericRule(kRule1, "temperature", op, threshold,
                                        hysteresis)),
      kFanOnlyAutomationCapabilities, snapshot, error);
  TEST_ASSERT_TRUE_MESSAGE(parsed, error.c_str());
  AutomationController controller(snapshot, kFanOnlyAutomationCapabilities,
                                 [](const AutomationSnapshot&,
                                    const std::string&) { return true; });
  for (std::size_t i = 0; i < count; ++i) {
    const std::vector<AutomationOutcome> outcomes = controller.onSample(
        sampleNumber(Metric::Temperature, values[i]),
        static_cast<uint32_t>(1000 + i * 100), succeed);
    if (expectedEdges[i] < 0) {
      TEST_ASSERT_EQUAL_UINT_MESSAGE(0, outcomes.size(), op);
    } else {
      TEST_ASSERT_EQUAL_UINT_MESSAGE(1, outcomes.size(), op);
      TEST_ASSERT_EQUAL_INT(expectedEdges[i] == 0
                                ? static_cast<int>(AutomationEdge::Activated)
                                : static_cast<int>(AutomationEdge::Deactivated),
                            static_cast<int>(outcomes[0].edge));
      TEST_ASSERT_EQUAL_STRING(kRule1, outcomes[0].ruleId.c_str());
    }
  }
}

}  // namespace

void setUp(void) { ensureSchemaSamples(); }
void tearDown(void) {}

void test_snapshot_parses_all_actions_and_sorts_rules(void) {
  const std::string allActions =
      "[" + fanAction(true) + "," + powerAction("ambient_light", true) + "," +
      brightnessAction(100) + "," + colorAction(255, 180, 100) + "," +
      powerAction("buzzer", false) + "," + powerAction("display", true) + "]";
  const std::string allActionsRule = numericRule(
      kRule1, "temperature", "gt", 30.0, -1.0, -1, false, 10, true, 1,
      allActions);
  AutomationSnapshot all = parseValid(automationEnvelope(1, allActionsRule),
                                      kAllAutomationCapabilities);
  TEST_ASSERT_EQUAL_INT(1, static_cast<int>(all.rules.size()));
  TEST_ASSERT_EQUAL_INT(6, static_cast<int>(all.rules[0].onTrue.size()));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationActionKind::FanSetPower),
                        static_cast<int>(all.rules[0].onTrue[0].kind));
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(AutomationActionKind::AmbientLightSetBrightness),
      static_cast<int>(all.rules[0].onTrue[2].kind));
  TEST_ASSERT_EQUAL_INT(100, all.rules[0].onTrue[2].brightness);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(AutomationActionKind::AmbientLightSetColor),
      static_cast<int>(all.rules[0].onTrue[3].kind));
  TEST_ASSERT_EQUAL_INT(255, all.rules[0].onTrue[3].red);
  TEST_ASSERT_EQUAL_INT(180, all.rules[0].onTrue[3].green);
  TEST_ASSERT_EQUAL_INT(100, all.rules[0].onTrue[3].blue);
  TEST_ASSERT_EQUAL_INT(
      static_cast<int>(AutomationActionKind::DisplaySetPower),
      static_cast<int>(all.rules[0].onTrue[5].kind));

  const std::string unsorted =
      numericRule(kRule2, "temperature", "gt", 30.0, -1.0, -1, true, 200) +
      "," +
      numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, true, 100);
  AutomationSnapshot sorted = parseValid(automationEnvelope(1, unsorted),
                                        kFanOnlyAutomationCapabilities);
  TEST_ASSERT_EQUAL_INT(2, static_cast<int>(sorted.rules.size()));
  TEST_ASSERT_EQUAL_STRING(kRule1, sorted.rules[0].ruleId.c_str());
  TEST_ASSERT_EQUAL_STRING(kRule2, sorted.rules[1].ruleId.c_str());
  TEST_ASSERT_EQUAL_INT(100, static_cast<int>(sorted.rules[0].priority));
  TEST_ASSERT_EQUAL_INT(200, static_cast<int>(sorted.rules[1].priority));
}

void test_snapshot_rejects_invalid_fields_actions_and_limits(void) {
  const std::string base =
      numericRule(kRule1, "temperature", "gt", 30.0, 1.0);
  AutomationSnapshot snapshot;
  std::string error;

  // Empty rules are valid protocol snapshots.
  TEST_ASSERT_TRUE(parseAutomationPayload(
      automationEnvelope(1, ""), kFanOnlyAutomationCapabilities, snapshot,
      error));
  TEST_ASSERT_TRUE(snapshot.rules.empty());

  // A 17th rule exceeds the per-device snapshot limit.
  std::string seventeen;
  for (int i = 0; i < 17; ++i) {
    char id[48];
    std::snprintf(id, sizeof(id), "a0000000-0000-4000-8000-%012x", i);
    if (i > 0) {
      seventeen += ",";
    }
    seventeen += numericRule(id, "temperature", "gt", 30.0);
  }
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(1, seventeen), kFanOnlyAutomationCapabilities));

  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(1, numericRule(kRule1, "temperature", "gt", 30.0) +
                                "," +
                                numericRule(kRule1, "humidity", "gt", 50.0)),
      kFanOnlyAutomationCapabilities));

  std::string unknownRuleField = base;
  unknownRuleField.replace(unknownRuleField.find("\"priority\":"), 11,
                           "\"enabled\":true,\"priority\":");
  TEST_ASSERT_TRUE(rejectsPayload(automationEnvelope(1, unknownRuleField),
                                  kFanOnlyAutomationCapabilities));

  std::string unknownConditionField = base;
  const std::string marker = "\"condition\":{";
  unknownConditionField.replace(unknownConditionField.find(marker), marker.size(),
                                "\"condition\":{\"bogus\":1,");
  TEST_ASSERT_TRUE(rejectsPayload(automationEnvelope(1, unknownConditionField),
                                  kFanOnlyAutomationCapabilities));

  const std::string unknownAction =
      "[{\"component\":\"fan\",\"action\":\"setSpeed\",\"params\":{\"value\":true}}]";
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false,
                         10, true, 1, unknownAction)),
      kFanOnlyAutomationCapabilities));

  const std::string flatColor =
      "[{\"component\":\"ambient_light\",\"action\":\"setColor\","
      "\"params\":{\"r\":1,\"g\":2,\"b\":3}}]";
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false,
                         10, true, 1, flatColor)),
      kAllAutomationCapabilities));

  const std::string zeroBrightness =
      "[" + brightnessAction(0) + "]";
  TEST_ASSERT_FALSE(rejectsPayload(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false,
                         10, true, 1, zeroBrightness)),
      kAllAutomationCapabilities));

  const std::string tooBright =
      "[" + brightnessAction(101) + "]";
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false,
                         10, true, 1, tooBright)),
      kAllAutomationCapabilities));

  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(1, numericRule(kRule1, "temperature", "eq", 30.0,
                                        0.5)),
      kFanOnlyAutomationCapabilities));
  TEST_ASSERT_FALSE(rejectsPayload(
      automationEnvelope(1, numericRule(kRule1, "temperature", "eq", 30.0,
                                        0.0)),
      kFanOnlyAutomationCapabilities));
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(1, numericRule(kRule1, "temperature", "ne", 30.0,
                                        0.1)),
      kFanOnlyAutomationCapabilities));
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(1, presenceRule(kRule1, "eq", true, true)),
      kFanOnlyAutomationCapabilities));
  TEST_ASSERT_TRUE(rejectsPayload(
      automationEnvelope(
          1, presenceRule(kRule1, "gt", true)),
      kFanOnlyAutomationCapabilities));

  // The real actuator is fan-only. With only fan enabled, other actions must
  // be rejected; the same payload is schema-valid under all capabilities.
  const std::string ambientRule = numericRule(
      kRule1, "temperature", "gt", 30.0, -1.0, -1, false, 10, true, 1,
      "[" + powerAction("ambient_light", true) + "]");
  TEST_ASSERT_TRUE(rejectsPayload(automationEnvelope(1, ambientRule),
                                  kFanOnlyAutomationCapabilities));
  TEST_ASSERT_FALSE(rejectsPayload(automationEnvelope(1, ambientRule),
                                   kAllAutomationCapabilities));
}

void test_higher_snapshot_persists_resets_and_immediately_evaluates(void) {
  AutomationSnapshot initial;
  initial.automationVersion = 1;
  PersistSpy spy;
  AutomationController controller(
      initial, kFanOnlyAutomationCapabilities,
      [&](const AutomationSnapshot& snapshot, const std::string& raw) {
        return spy(snapshot, raw);
      });

  TEST_ASSERT_TRUE(
      controller.onSample(sampleNumber(Metric::Temperature, 31.0), 100, succeed)
          .empty());

  const std::string version2 = automationEnvelope(
      2, numericRule(kRule1, "temperature", "gt", 30.0), kMessage2);
  AutomationDecision decision = controller.accept(version2, 200, succeed);
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_TRUE(decision.changed);
  TEST_ASSERT_EQUAL_INT64(2, decision.reportedVersion);
  TEST_ASSERT_EQUAL_STRING(kMessage2, decision.messageId.c_str());
  TEST_ASSERT_EQUAL_INT(1, spy.calls);
  TEST_ASSERT_EQUAL_INT(2, static_cast<int>(controller.snapshot().automationVersion));
  TEST_ASSERT_EQUAL_INT(1, static_cast<int>(controller.snapshot().rules.size()));
  TEST_ASSERT_EQUAL_UINT(1, decision.outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(decision.outcomes[0].edge));
  TEST_ASSERT_EQUAL_STRING(kRule1, decision.outcomes[0].ruleId.c_str());
  TEST_ASSERT_EQUAL_INT64(1, decision.outcomes[0].ruleVersion);

  // Duplicate snapshot: idempotent success, no reset/replay and no NVS write.
  const std::string repeated = automationEnvelope(
      2, numericRule(kRule1, "temperature", "gt", 30.0), kMessage1);
  decision = controller.accept(repeated, 300, succeed);
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_FALSE(decision.changed);
  TEST_ASSERT_EQUAL_INT64(2, decision.reportedVersion);
  TEST_ASSERT_EQUAL_INT(1, spy.calls);
  TEST_ASSERT_TRUE(decision.outcomes.empty());
  TEST_ASSERT_TRUE(
      controller.onSample(sampleNumber(Metric::Temperature, 31.0), 310, succeed)
          .empty());

  // Older snapshot: success with the currently applied version, no rollback.
  const std::string version1 =
      automationEnvelope(1, numericRule(kRule1, "temperature", "gt", 10.0));
  decision = controller.accept(version1, 400, succeed);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_FALSE(decision.changed);
  TEST_ASSERT_EQUAL_INT64(2, decision.reportedVersion);
  TEST_ASSERT_EQUAL_INT(1, spy.calls);
  TEST_ASSERT_EQUAL_INT(2, static_cast<int>(controller.snapshot().automationVersion));
  TEST_ASSERT_TRUE(std::fabs(30.0 - controller.snapshot().rules[0].value) < 1e-9);
  TEST_ASSERT_TRUE(
      controller.onSample(sampleNumber(Metric::Temperature, 31.0), 500, succeed)
          .empty());

  // A higher valid snapshot with no rules is allowed and clears the snapshot.
  decision = controller.accept(automationEnvelope(3, ""), 600, succeed);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_TRUE(decision.changed);
  TEST_ASSERT_EQUAL_INT64(3, decision.reportedVersion);
  TEST_ASSERT_EQUAL_INT(2, spy.calls);
  TEST_ASSERT_TRUE(controller.snapshot().rules.empty());
}

void test_higher_snapshot_failure_keeps_old_snapshot_and_runtime(void) {
  AutomationSnapshot initial = parseValid(
      automationEnvelope(1, numericRule(kRule1, "temperature", "gt", 30.0)),
      kFanOnlyAutomationCapabilities);
  PersistSpy spy;
  AutomationController controller(
      initial, kFanOnlyAutomationCapabilities,
      [&](const AutomationSnapshot& snapshot, const std::string& raw) {
        return spy(snapshot, raw);
      });
  std::vector<AutomationOutcome> outcomes = controller.onSample(
      sampleNumber(Metric::Temperature, 31.0), 100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));

  // Validation failure: never call persistence, never reset runtime.
  const std::string invalid = automationEnvelope(
      2,
      numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, true, 10, true,
                  1, "[" + brightnessAction(50) + "]"));
  AutomationDecision decision = controller.accept(invalid, 200, succeed);
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_FALSE(decision.success);
  TEST_ASSERT_FALSE(decision.changed);
  TEST_ASSERT_EQUAL_STRING("AUTOMATION_APPLY_FAILED",
                           decision.errorCode.c_str());
  TEST_ASSERT_EQUAL_STRING(kMessage1, decision.messageId.c_str());
  TEST_ASSERT_EQUAL_INT64(2, decision.reportedVersion);
  TEST_ASSERT_FALSE(decision.errorMessage.empty());
  TEST_ASSERT_EQUAL_INT(0, spy.calls);
  TEST_ASSERT_EQUAL_INT64(1, controller.snapshot().automationVersion);
  TEST_ASSERT_TRUE(decision.outcomes.empty());

  // Persistence failure: old snapshot is still active and old runtime kept.
  spy.result = false;
  const std::string version2 = automationEnvelope(
      2, numericRule(kRule1, "temperature", "gt", 40.0), kMessage2);
  decision = controller.accept(version2, 250, succeed);
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_FALSE(decision.success);
  TEST_ASSERT_EQUAL_STRING("AUTOMATION_APPLY_FAILED",
                           decision.errorCode.c_str());
  TEST_ASSERT_EQUAL_INT64(2, decision.reportedVersion);
  TEST_ASSERT_EQUAL_INT(1, spy.calls);
  TEST_ASSERT_EQUAL_INT64(1, controller.snapshot().automationVersion);
  TEST_ASSERT_TRUE(std::fabs(30.0 - controller.snapshot().rules[0].value) < 1e-9);

  // Active remained true: another warm sample does not replay onTrue.
  TEST_ASSERT_TRUE(controller.onSample(sampleNumber(Metric::Temperature, 31.0),
                                      300, succeed)
                       .empty());
  // The old rule still evaluates a falling edge and emits onFalse.
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 29.0), 400,
                                 succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));
}

void test_unparseable_envelope_is_ignored_and_candidate_is_reliable(void) {
  AutomationSnapshot initial;
  PersistSpy spy;
  AutomationController controller(
      initial, kFanOnlyAutomationCapabilities,
      [&](const AutomationSnapshot& snapshot, const std::string& raw) {
        return spy(snapshot, raw);
      });
  AutomationCandidate candidate =
      inspectAutomationCandidate(automationEnvelope(3, ""));
  TEST_ASSERT_TRUE(candidate.reliable);
  TEST_ASSERT_EQUAL_STRING(kMessage1, candidate.messageId.c_str());
  TEST_ASSERT_EQUAL_INT64(3, candidate.automationVersion);

  AutomationDecision decision = controller.accept("{not json", 100, succeed);
  TEST_ASSERT_FALSE(decision.acknowledge);
  TEST_ASSERT_FALSE(decision.success);

  std::string wrongType = automationEnvelope(3, "");
  wrongType.replace(wrongType.find("\"type\":\"automation\""), 19,
                    "\"type\":\"config\"");
  decision = controller.accept(wrongType, 100, succeed);
  TEST_ASSERT_FALSE(decision.acknowledge);

  std::string badId = automationEnvelope(3, "");
  badId.replace(badId.find(kMessage1), std::strlen(kMessage1), "short");
  TEST_ASSERT_FALSE(inspectAutomationCandidate(badId).reliable);
  decision = controller.accept(badId, 100, succeed);
  TEST_ASSERT_FALSE(decision.acknowledge);
  TEST_ASSERT_EQUAL_INT(0, spy.calls);

  std::string brokenEnvelope = automationEnvelope(3, "");
  brokenEnvelope.replace(brokenEnvelope.find("\"source\":\"backend\""), 18,
                         "\"source\":\"esp32\"");
  decision = controller.accept(brokenEnvelope, 100, succeed);
  TEST_ASSERT_TRUE(decision.acknowledge);
  TEST_ASSERT_FALSE(decision.success);
  TEST_ASSERT_EQUAL_STRING("AUTOMATION_APPLY_FAILED",
                           decision.errorCode.c_str());
  TEST_ASSERT_EQUAL_INT64(3, decision.reportedVersion);
  TEST_ASSERT_EQUAL_INT(0, spy.calls);
  TEST_ASSERT_EQUAL_INT64(0, controller.snapshot().automationVersion);
}

void test_numeric_operators_and_hysteresis_boundaries(void) {
  {
    const double values[] = {30.0, 30.01, 28.01, 28.0, 30.0001};
    const int edges[] = {-1, 0, -1, 1, 0};
    numericSequence("gt", 30.0, 2.0, values, edges, 5);
  }
  {
    const double values[] = {29.99, 30.0, 28.0, 27.99, 30.0};
    const int edges[] = {-1, 0, -1, 1, 0};
    numericSequence("gte", 30.0, 2.0, values, edges, 5);
  }
  {
    const double values[] = {20.0, 19.99, 21.99, 22.0, 19.0};
    const int edges[] = {-1, 0, -1, 1, 0};
    numericSequence("lt", 20.0, 2.0, values, edges, 5);
  }
  {
    const double values[] = {20.01, 20.0, 22.0, 22.01, 20.0};
    const int edges[] = {-1, 0, -1, 1, 0};
    numericSequence("lte", 20.0, 2.0, values, edges, 5);
  }
  {
    // With zero hysteresis, equality neither enters gt/lte-strict boundaries
    // nor causes a duplicate edge.
    const double values[] = {30.0, 30.0, 30.5, 30.0, 30.0};
    const int edges[] = {-1, -1, 0, 1, -1};
    numericSequence("gt", 30.0, 0.0, values, edges, 5);
  }
  {
    const double values[] = {30.0, 30.0, 29.5, 30.0};
    const int edges[] = {0, -1, 1, 0};
    numericSequence("gte", 30.0, 0.0, values, edges, 4);
  }
}

void test_presence_and_equality_edges(void) {
  std::string error;
  AutomationSnapshot snapshot;
  TEST_ASSERT_TRUE(parseAutomationPayload(
      automationEnvelope(1, presenceRule(kRule1, "eq", true)),
      kFanOnlyAutomationCapabilities, snapshot, error));
  AutomationController eqController(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes =
      eqController.onSample(samplePresence(false), 100, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = eqController.onSample(samplePresence(true), 200, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = eqController.onSample(samplePresence(true), 300, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = eqController.onSample(samplePresence(false), 400, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));

  AutomationSnapshot neSnapshot;
  TEST_ASSERT_TRUE(parseAutomationPayload(
      automationEnvelope(1, presenceRule(kRule1, "ne", true)),
      kFanOnlyAutomationCapabilities, neSnapshot, error));
  AutomationController neController(
      neSnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  outcomes = neController.onSample(samplePresence(false), 100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = neController.onSample(samplePresence(false), 200, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = neController.onSample(samplePresence(true), 300, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));

  AutomationSnapshot numberSnapshot;
  TEST_ASSERT_TRUE(parseAutomationPayload(
      automationEnvelope(1, numericRule(kRule1, "humidity", "eq", 50.0)),
      kFanOnlyAutomationCapabilities, numberSnapshot, error));
  AutomationController numberController(
      numberSnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  outcomes = numberController.onSample(sampleNumber(Metric::Humidity, 50.0),
                                       100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = numberController.onSample(sampleNumber(Metric::Humidity, 50.1),
                                       200, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = numberController.onSample(sampleNumber(Metric::Humidity, 50.0),
                                       300, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));

  AutomationSnapshot neNumberSnapshot;
  TEST_ASSERT_TRUE(parseAutomationPayload(
      automationEnvelope(1, numericRule(kRule1, "humidity", "ne", 50.0)),
      kFanOnlyAutomationCapabilities, neNumberSnapshot, error));
  AutomationController neNumberController(
      neNumberSnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  outcomes = neNumberController.onSample(sampleNumber(Metric::Humidity, 20.0),
                                         100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = neNumberController.onSample(sampleNumber(Metric::Humidity, 50.0),
                                         200, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));
  outcomes = neNumberController.onSample(sampleNumber(Metric::Humidity, 50.1),
                                         300, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_invalid_and_missing_metric_does_not_change_runtime(void) {
  AutomationSnapshot snapshot = parseValid(
      automationEnvelope(1, numericRule(kRule1, "temperature", "gt", 30.0)),
      kFanOnlyAutomationCapabilities);
  AutomationController controller(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes = controller.onSample(
      sampleNumber(Metric::Temperature, 31.0), 100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());

  // A fresh sample with temperature invalid and another metric valid: the
  // temperature rule is not evaluated and active remains true.
  SensorSnapshot invalidTemperature = makeInvalidSnapshot();
  setNumberReading(invalidTemperature, Metric::Humidity, 70.0);
  outcomes = controller.onSample(invalidTemperature, 200, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 35.0), 300,
                                 succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 29.0), 400,
                                 succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));

  // Invalid data does not enter a rule either.
  outcomes = controller.onSample(makeInvalidSnapshot(), 500, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 31.0), 600,
                                 succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_cooldown_suppresses_edges_without_catch_up(void) {
  AutomationSnapshot snapshot = parseValid(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, 10000)),
      kFanOnlyAutomationCapabilities);
  AutomationController controller(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes;
  int edges = 0;

  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 31.0), 1000,
                                 succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  ++edges;

  // Falling edge inside cooldown is suppressed but changes active.
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 29.0), 2000,
                                 succeed)
                       .empty());
  // Rising edge inside cooldown is also suppressed (active changes back).
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 5000,
                                 succeed)
                       .empty());
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 29.0), 9000,
                                 succeed)
                       .empty());
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 10999,
                                 succeed)
                       .empty());
  // Exactly 10000 ms after the last allowed trigger, another edge is allowed.
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 29.0),
                                 11000, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Deactivated),
                        static_cast<int>(outcomes[0].edge));
  edges += 2;
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 31.0),
                                 21000, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  edges += 1;
  TEST_ASSERT_EQUAL_INT(4, edges);
}

void test_missing_on_false_does_not_consume_cooldown(void) {
  AutomationSnapshot snapshot = parseValid(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, 10000, false)),
      kFanOnlyAutomationCapabilities);
  AutomationController controller(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes = controller.onSample(
      sampleNumber(Metric::Temperature, 31.0), 0, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));

  // Deactivation has no onFalse actions: no outcome and no cooldown stamp.
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 29.0),
                                 10000, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 31.0),
                                 10001, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_failed_actions_still_consume_cooldown(void) {
  AutomationSnapshot snapshot = parseValid(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, 10000)),
      kFanOnlyAutomationCapabilities);
  AutomationController controller(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  const AutomationActionExecutor failing =
      [](const AutomationAction&) {
        AutomationActionResult result;
        result.success = false;
        result.errorCode = "COMMAND_EXECUTION_FAILED";
        result.errorMessage = "simulated GPIO failure";
        return result;
      };
  std::vector<AutomationOutcome> outcomes = controller.onSample(
      sampleNumber(Metric::Temperature, 31.0), 0, failing);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_FALSE(outcomes[0].success);
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED",
                           outcomes[0].errorCode.c_str());
  // The failed activation still records lastTriggeredAt=0, so the falling
  // edge at 5000 is suppressed yet active becomes false.
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 29.0),
                                 5000, succeed);
  TEST_ASSERT_TRUE(outcomes.empty());
  outcomes = controller.onSample(sampleNumber(Metric::Temperature, 31.0),
                                 10000, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_priority_then_rule_id_order_and_partial_action_failure(void) {
  DeviceState state;
  bool pinValue = false;
  int pinWrites = 0;
  DeviceActionExecutor actuator(state, [&](bool value) {
    pinValue = value;
    ++pinWrites;
    return true;
  });
  const AutomationActionExecutor execute =
      [&](const AutomationAction& action) { return actuator.execute(action); };

  const std::string priorityRules =
      numericRule(kRule2, "temperature", "gt", 30.0, -1.0, -1, false, 200,
                  false) +
      "," +
      numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false, 100,
                  true);
  AutomationSnapshot prioritySnapshot = parseValid(
      automationEnvelope(1, priorityRules), kFanOnlyAutomationCapabilities);
  AutomationController priorityController(
      prioritySnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes = priorityController.onSample(
      sampleNumber(Metric::Temperature, 31.0), 100, execute);
  TEST_ASSERT_EQUAL_UINT(2, outcomes.size());
  TEST_ASSERT_EQUAL_STRING(kRule1, outcomes[0].ruleId.c_str());
  TEST_ASSERT_EQUAL_STRING(kRule2, outcomes[1].ruleId.c_str());
  TEST_ASSERT_TRUE(outcomes[0].success);
  TEST_ASSERT_TRUE(outcomes[1].success);
  TEST_ASSERT_EQUAL_INT(2, pinWrites);
  TEST_ASSERT_FALSE(pinValue);
  TEST_ASSERT_FALSE(state.fanPower);

  // Same priority: ruleId ASC; the later (larger id) rule overwrites state.
  DeviceState tieState;
  bool tiePin = false;
  DeviceActionExecutor tieActuator(tieState, [&](bool value) {
    tiePin = value;
    return true;
  });
  const AutomationActionExecutor tieExecute = [&](const AutomationAction& action) {
    return tieActuator.execute(action);
  };
  const std::string tieRules =
      numericRule(kRule2, "temperature", "gt", 30.0, -1.0, -1, false, 50,
                  false) +
      "," +
      numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, false, 50,
                  true);
  AutomationSnapshot tieSnapshot = parseValid(
      automationEnvelope(1, tieRules), kFanOnlyAutomationCapabilities);
  AutomationController tieController(
      tieSnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  outcomes = tieController.onSample(sampleNumber(Metric::Temperature, 31.0),
                                    100, tieExecute);
  TEST_ASSERT_EQUAL_UINT(2, outcomes.size());
  TEST_ASSERT_EQUAL_STRING(kRule1, outcomes[0].ruleId.c_str());
  TEST_ASSERT_EQUAL_STRING(kRule2, outcomes[1].ruleId.c_str());
  TEST_ASSERT_FALSE(tiePin);
  TEST_ASSERT_FALSE(tieState.fanPower);

  // Two actions on one edge: the first fails, the second still runs; the
  // outcome reports the first failure and success=false.
  const std::string twoActions =
      "[" + fanAction(true) + "," + fanAction(false) + "]";
  AutomationSnapshot multiSnapshot = parseValid(
      automationEnvelope(
          1, numericRule(kRule1, "temperature", "gt", 30.0, -1.0, -1, true,
                         10, true, 1, twoActions)),
      kFanOnlyAutomationCapabilities);
  AutomationController multiController(
      multiSnapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  int calls = 0;
  const AutomationActionExecutor firstFails =
      [&](const AutomationAction&) {
        ++calls;
        AutomationActionResult result;
        if (calls == 1) {
          result.success = false;
          result.errorCode = "COMMAND_EXECUTION_FAILED";
          result.errorMessage = "first failure";
        } else {
          result.success = true;
        }
        return result;
      };
  outcomes = multiController.onSample(sampleNumber(Metric::Temperature, 31.0),
                                      100, firstFails);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(2, calls);
  TEST_ASSERT_FALSE(outcomes[0].success);
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED",
                           outcomes[0].errorCode.c_str());
  TEST_ASSERT_EQUAL_STRING("first failure",
                           outcomes[0].errorMessage.c_str());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_mode_transitions_rebuild_runtime_and_immediately_evaluate(void) {
  const std::string rules =
      numericRule(kRule1, "temperature", "gt", 30.0);
  AutomationSnapshot snapshot = parseValid(
      automationEnvelope(1, rules), kFanOnlyAutomationCapabilities);
  AutomationController controller(
      snapshot, kFanOnlyAutomationCapabilities,
      [](const AutomationSnapshot&, const std::string&) { return true; });
  std::vector<AutomationOutcome> outcomes = controller.onSample(
      sampleNumber(Metric::Temperature, 31.0), 100, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));

  // Repeating automatic is not a reset.
  TEST_ASSERT_TRUE(controller.setMode(AutomationMode::Automatic, 150, succeed)
                       .empty());
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 160,
                                 succeed)
                       .empty());

  // Switching to manual stops evaluation but caches valid readings.
  TEST_ASSERT_TRUE(controller.setMode(AutomationMode::Manual, 200, succeed)
                       .empty());
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 300,
                                 succeed)
                       .empty());
  TEST_ASSERT_TRUE(controller.setMode(AutomationMode::Manual, 350, succeed)
                       .empty());
  // Manual -> automatic resets active and immediately evaluates cache 31.
  outcomes = controller.setMode(AutomationMode::Automatic, 400, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
  TEST_ASSERT_TRUE(controller
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 500,
                                 succeed)
                       .empty());

  // A higher snapshot may be accepted in manual mode (persist + swap), but
  // must not evaluate until automatic mode is entered with the cached value.
  TEST_ASSERT_TRUE(controller.setMode(AutomationMode::Manual, 600, succeed)
                       .empty());
  PersistSpy spy;
  AutomationController manualController(
      snapshot, kFanOnlyAutomationCapabilities,
      [&](const AutomationSnapshot& next, const std::string& raw) {
        return spy(next, raw);
      });
  // Prime the latest-valid cache in automatic, then enter manual.
  TEST_ASSERT_EQUAL_UINT(
      1, manualController.onSample(sampleNumber(Metric::Temperature, 31.0),
                                   100, succeed).size());
  TEST_ASSERT_TRUE(manualController.setMode(AutomationMode::Manual, 200,
                                             succeed).empty());
  AutomationDecision decision = manualController.accept(
      automationEnvelope(2, numericRule(kRule1, "temperature", "gt", 25.0)),
      300, succeed);
  TEST_ASSERT_TRUE(decision.success);
  TEST_ASSERT_TRUE(decision.changed);
  TEST_ASSERT_EQUAL_INT(1, spy.calls);
  TEST_ASSERT_TRUE(decision.outcomes.empty());
  TEST_ASSERT_TRUE(manualController
                       .onSample(sampleNumber(Metric::Temperature, 31.0), 350,
                                 succeed)
                       .empty());
  outcomes = manualController.setMode(AutomationMode::Automatic, 400, succeed);
  TEST_ASSERT_EQUAL_UINT(1, outcomes.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AutomationEdge::Activated),
                        static_cast<int>(outcomes[0].edge));
}

void test_device_action_executor_reuses_fan_actuator_and_fails_honestly(void) {
  DeviceState state;
  bool gpio = false;
  int writes = 0;
  DeviceActionExecutor actuator(state, [&](bool value) {
    ++writes;
    gpio = value;
    return true;
  });
  AutomationAction fanOff;
  fanOff.kind = AutomationActionKind::FanSetPower;
  fanOff.boolValue = false;
  AutomationActionResult result = actuator.execute(fanOff);
  TEST_ASSERT_TRUE(result.success);
  TEST_ASSERT_EQUAL_INT(1, writes);
  TEST_ASSERT_FALSE(gpio);
  TEST_ASSERT_FALSE(state.fanPower);

  AutomationAction fanOn = fanOff;
  fanOn.boolValue = true;
  result = actuator.execute(fanOn);
  TEST_ASSERT_TRUE(result.success);
  TEST_ASSERT_TRUE(state.fanPower);
  TEST_ASSERT_TRUE(gpio);

  DeviceActionExecutor failing(state, [](bool) { return false; });
  result = failing.execute(fanOff);
  TEST_ASSERT_FALSE(result.success);
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED", result.errorCode.c_str());
  TEST_ASSERT_FALSE(result.errorMessage.empty());
  TEST_ASSERT_TRUE(state.fanPower);  // failed GPIO write leaves state unchanged

  AutomationAction ambient;
  ambient.kind = AutomationActionKind::AmbientLightSetPower;
  ambient.boolValue = true;
  result = actuator.execute(ambient);
  TEST_ASSERT_FALSE(result.success);
  TEST_ASSERT_EQUAL_STRING("COMMAND_UNSUPPORTED", result.errorCode.c_str());
  TEST_ASSERT_EQUAL_INT(2, writes);
  TEST_ASSERT_TRUE(state.fanPower);
}

void test_automation_event_builders_have_required_correlation_and_error(void) {
  const std::string appliedOk = buildAutomationAppliedJson(
      kMessage2, kMessage1, 1797865796100, 4, true);
  const std::string appliedFail = buildAutomationAppliedJson(
      kMessage2, kMessage1, 1797865796100, 5, false, "snapshot rejected");
  const std::string executedOk = buildAutomationExecutedJson(
      kMessage2, 1797865850000, kRule1, 2, AutomationEdge::Activated, true);
  const std::string executedFail = buildAutomationExecutedJson(
      kMessage2, 1797865850000, kRule1, 2, AutomationEdge::Deactivated, false,
      "COMMAND_EXECUTION_FAILED", "Fan GPIO write failed");

  JsonDocument ok;
  TEST_ASSERT_FALSE(deserializeJson(ok, appliedOk));
  TEST_ASSERT_EQUAL_STRING("event", ok["type"] | "");
  TEST_ASSERT_EQUAL_STRING(kMessage1, ok["correlationId"] | "");
  TEST_ASSERT_EQUAL_STRING("automation_applied", ok["data"]["eventType"] | "");
  TEST_ASSERT_EQUAL_STRING("INFO", ok["data"]["severity"] | "");
  TEST_ASSERT_FALSE(ok["data"]["error"].is<JsonObject>());

  JsonDocument fail;
  TEST_ASSERT_FALSE(deserializeJson(fail, appliedFail));
  TEST_ASSERT_EQUAL_STRING("ERROR", fail["data"]["severity"] | "");
  TEST_ASSERT_FALSE(fail["data"]["success"] | true);
  TEST_ASSERT_EQUAL_STRING("AUTOMATION_APPLY_FAILED",
                           fail["data"]["error"]["code"] | "");
  TEST_ASSERT_EQUAL_STRING("snapshot rejected",
                           fail["data"]["error"]["message"] | "");

  JsonDocument executed;
  TEST_ASSERT_FALSE(deserializeJson(executed, executedOk));
  TEST_ASSERT_TRUE(executed["correlationId"].isNull());
  TEST_ASSERT_EQUAL_STRING("automation_executed",
                           executed["data"]["eventType"] | "");
  TEST_ASSERT_EQUAL_STRING("INFO", executed["data"]["severity"] | "");
  TEST_ASSERT_EQUAL_STRING("activated", executed["data"]["edge"] | "");
  TEST_ASSERT_FALSE(executed["data"]["error"].is<JsonObject>());

  JsonDocument executedError;
  TEST_ASSERT_FALSE(deserializeJson(executedError, executedFail));
  TEST_ASSERT_EQUAL_STRING("ERROR",
                           executedError["data"]["severity"] | "");
  TEST_ASSERT_FALSE(executedError["data"]["success"] | true);
  TEST_ASSERT_EQUAL_STRING("COMMAND_EXECUTION_FAILED",
                           executedError["data"]["error"]["code"] | "");
  TEST_ASSERT_FALSE(executedError["correlationId"].is<const char*>());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_snapshot_parses_all_actions_and_sorts_rules);
  RUN_TEST(test_snapshot_rejects_invalid_fields_actions_and_limits);
  RUN_TEST(test_higher_snapshot_persists_resets_and_immediately_evaluates);
  RUN_TEST(test_higher_snapshot_failure_keeps_old_snapshot_and_runtime);
  RUN_TEST(test_unparseable_envelope_is_ignored_and_candidate_is_reliable);
  RUN_TEST(test_numeric_operators_and_hysteresis_boundaries);
  RUN_TEST(test_presence_and_equality_edges);
  RUN_TEST(test_invalid_and_missing_metric_does_not_change_runtime);
  RUN_TEST(test_cooldown_suppresses_edges_without_catch_up);
  RUN_TEST(test_missing_on_false_does_not_consume_cooldown);
  RUN_TEST(test_failed_actions_still_consume_cooldown);
  RUN_TEST(test_priority_then_rule_id_order_and_partial_action_failure);
  RUN_TEST(test_mode_transitions_rebuild_runtime_and_immediately_evaluate);
  RUN_TEST(test_device_action_executor_reuses_fan_actuator_and_fails_honestly);
  RUN_TEST(test_automation_event_builders_have_required_correlation_and_error);
  return UNITY_END();
}
