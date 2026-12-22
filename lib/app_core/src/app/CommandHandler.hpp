#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "app/Protocol.hpp"

namespace app {

enum class CommandKind {
  Ignore,          // malformed envelope / not a command: log only, cannot safely correlate
  Unsupported,     // valid envelope and data shape, but not the one implemented command
  ParamsInvalid,   // command data/params shape or type invalid
  Expired,         // now >= expiresAt (after whitelist and params validation)
  FanSetPower,     // valid, executable fan.setPower
};

struct CommandCheck {
  CommandKind kind = CommandKind::Ignore;
  std::string messageId;
  std::string commandId;  // inbound envelope.correlationId
  bool targetPower = false;
  std::string diagnostic;
};

// Pure parser/validator for an inbound command payload. It never mutates any
// state or touches hardware.
CommandCheck checkCommandPayload(const std::string& payload, int64_t nowMs);

// Owns the protocol state machine pieces that are safe to unit-test on a host:
// recent-32 messageId deduplication, successful-command correlation replay,
// ACK/result building and the complete-state snapshot after success. GPIO
// execution is delegated to the caller through the two-phase Batch interface.
class CommandHandler {
 public:
  using IdFactory = std::function<std::string()>;

  struct Batch {
    std::vector<OutgoingMessage> replies;
    bool executeFan = false;
    bool fanPower = false;
  };

  CommandHandler(DeviceState& state, IdFactory newMessageId);

  // Call when an inbound command arrives. For a new valid fan.setPower command
  // replies contains only ACK accepted=true stage=received and executeFan=true:
  // publish the ACK first, perform the GPIO write, then call
  // completeFanExecution(). Rejections/replays are fully resolved here.
  Batch onCommand(const std::string& payload, int64_t nowMs);

  // Call exactly once after an onCommand() result with executeFan=true.
  Batch completeFanExecution(bool gpioOk, int64_t nowMs);

  // Clears a pending execution without touching the device state or building
  // replies. Used when the ACK could not be handed to MQTT, so executing would
  // violate the ACK-before-execution ordering. The pending command is removed
  // from the cache, allowing a broker retry to be handled as a fresh command.
  void abortPending();

  bool hasPendingExecution() const { return pending_; }
  std::size_t recentCount() const { return recent_.size(); }
  static constexpr std::size_t kRecentCapacity = 32;

 private:
  struct Entry {
    std::string messageId;
    std::string commandId;
    bool success = false;
    bool reportedPower = false;
    std::string ackJson;
    std::string resultJson;
  };

  const Entry* findMessageId(const std::string& messageId) const;
  const Entry* findSuccessfulCommandId(const std::string& commandId) const;
  Entry* findPendingEntry();
  void remember(const Entry& entry);
  std::string nextId();

  DeviceState& state_;
  IdFactory newMessageId_;
  std::deque<Entry> recent_;
  bool pending_ = false;
  bool pendingPower_ = false;
  std::string pendingMessageId_;
  std::string pendingCommandId_;
};

}  // namespace app
