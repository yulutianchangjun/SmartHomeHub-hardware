#include "app/FanControl.h"

#include <Arduino.h>
#include <driver/gpio.h>

namespace app {
namespace {

void forceOutputLow(int pin) {
  // Write LOW before enabling the output latch, then hold it LOW.
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
}

}  // namespace

FanControl::FanControl(int fanGpio, int buzzerGpio)
    : fanGpio_(fanGpio), buzzerGpio_(buzzerGpio) {}

void FanControl::begin() {
  // The buzzer has no external base pull-down; silence it first. GPIO26 has
  // an external pull-down and is forced LOW as well. Both stay LOW until an
  // explicitly acknowledged fan command is executed.
  forceOutputLow(buzzerGpio_);
  forceOutputLow(fanGpio_);

  Serial.printf(
      "[gpio] outputs ready: fan=GPIO%d LOW (off), buzzer=GPIO%d LOW (off); "
      "GPIO12 untouched\n",
      fanGpio_, buzzerGpio_);
}

bool FanControl::setPower(bool power) {
  const esp_err_t err =
      gpio_set_level(static_cast<gpio_num_t>(fanGpio_), power ? 1 : 0);
  if (err != ESP_OK) {
    Serial.printf("[gpio] fan write failed: gpio_set_level err=%d\n",
                  static_cast<int>(err));
    return false;
  }
  Serial.printf("[gpio] fan=GPIO%d -> %s\n", fanGpio_,
                power ? "HIGH (on)" : "LOW (off)");
  return true;
}

}  // namespace app
