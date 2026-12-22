#pragma once

namespace app {

// Owns the only two permitted boot outputs: the fan control pin (remote
// on/off) and the buzzer pin (forced LOW for safety and never controllable
// remotely). GPIO12 and every other pin are deliberately left untouched.
class FanControl {
 public:
  FanControl(int fanGpio, int buzzerGpio);

  // Drive both outputs LOW as early as possible after reset. The buzzer goes
  // first because it has no external pull-down.
  void begin();

  // Drive the fan pin high (on) or low (off). Returns false if the GPIO write
  // fails; the caller must report that result to the server.
  bool setPower(bool power);

 private:
  int fanGpio_;
  int buzzerGpio_;
};

}  // namespace app
