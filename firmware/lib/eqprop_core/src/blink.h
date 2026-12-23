// What the Nano's L LED shows after the self-test. Kept to two states so
// nobody has to count blinks:
//
//   steady on      the self-test passed, with or without warnings
//   fast flashing  something failed; the serial report says what
//
// update is non-blocking: call ledOn() often with the current time.
#pragma once
#include <stdint.h>

namespace eqprop {

class StatusLight {
 public:
  static constexpr uint16_t kFlashHalfPeriodMs = 100;  // 5 flashes per second

  void start(bool passed, uint32_t nowMs) {
    passed_ = passed;
    t0_ = nowMs;
  }
  bool passed() const { return passed_; }

  bool ledOn(uint32_t nowMs) const {
    if (passed_) return true;
    return ((nowMs - t0_) / kFlashHalfPeriodMs) % 2 == 0;
  }

 private:
  bool passed_ = true;
  uint32_t t0_ = 0;
};

}  // namespace eqprop
