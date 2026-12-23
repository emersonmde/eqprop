// Standalone use: SW3 starts and stops training, the L LED shows the
// expected answer while training, and a passed run is saved and switched
// to inference (SW1/SW2 drive the inputs, the green LEDs show the answer).
//
// The L LED has one meaning per state, whatever got the board there:
//   steady on      self-test passed, no trained weights: press SW3 to train
//   off            trained weights loaded (just trained, or from EEPROM at
//                  boot): inference, SW1/SW2 drive the inputs
//   expected (0/1) training: on = the case being measured should give 1
//   3 slow blinks  training just passed (then off)
//   fast flash     something is wrong; serial says what. Self-test faults
//                  (main.cpp, nothing else runs) or a training run that
//                  failed (epoch limit, ADC lost, calibration): SW3 retries.
//
// Button (repo docs/usability-revision.md): A6 read as analog; below 1/4
// of full scale = pressed, above 3/4 = released, in between ignored; a
// state counts only after 20 ms stable; a press needs a release first, so
// a button held at power-on does nothing until it is let go. During
// training it is polled only between completed free/nudged measurements.
#pragma once
#include <stdint.h>

#include "blink.h"
#include "hal.h"
#include "self_test.h"
#include "trainer.h"
#include "weights_store.h"

namespace eqprop {

namespace ui {
constexpr uint16_t kPressedBelow = 256;   // of 1023
constexpr uint16_t kReleasedAbove = 768;
constexpr uint8_t kStableMs = 20;
constexpr uint8_t kPollStepMs = 5;
constexpr uint16_t kMaxEpochs = 3000;
constexpr uint8_t kPassBlinks = 3;
constexpr uint16_t kPassBlinkMs = 400;  // on, then off, each blink
}  // namespace ui

class Button {
 public:
  explicit Button(Hal& hal) : hal_(hal) {}
  // Take the current state as the starting point (held = must release).
  void begin();
  // True once for each new debounced press. Blocks up to 20 ms only when
  // the reading has changed.
  bool pressed();

 private:
  int8_t state();  // 1 pressed, 0 released, -1 in between
  Hal& hal_;
  bool down_ = true;
};

class Controller : public TrainHooks {
 public:
  enum Mode : uint8_t { kIdle, kTraining };
  enum Light : uint8_t { kLightReady, kLightTrained, kLightFault };
  Controller(Hal& hal, Trainer& trainer, const Network& net)
      : hal_(hal), trainer_(trainer), net_(net), button_(hal) {}

  // After a passed self-test: load saved weights if any, then inference.
  void begin(const PostResult& post);
  // Call from loop(): a press starts training (also after a failed run);
  // keeps the fault flash going.
  void poll();
  // Calibrate, train from fresh weights, then save / show / infer.
  TrainResult train(uint32_t seed);

  Mode mode() const { return mode_; }
  bool restored() const { return restored_; }
  bool trainedSinceBoot() const { return trained_; }
  bool restoreSaved();
  Light light() const { return light_; }
  // Epoch limit for train(); tests lower it to force a failed run.
  uint16_t maxEpochs = ui::kMaxEpochs;

  // TrainHooks
  void onSample(uint8_t i, bool expectHigh) override;
  bool stopRequested() override;

 private:
  void showPass();
  void setLight(Light l);
  Hal& hal_;
  Trainer& trainer_;
  const Network& net_;
  Button button_;
  Mode mode_ = kIdle;
  bool restored_ = false;
  bool trained_ = false;
  Light light_ = kLightReady;
  StatusLight flash_;  // fast flash while light_ is kLightFault
  bool flashOn_ = false;
};

}  // namespace eqprop
