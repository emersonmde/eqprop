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
//   off while SW3 is held, then steady on at 3 s: the weights were wiped.
//
// SW3: a short press when not training starts training when it is let
// go. Where SW1 and SW2 sit at that moment picks the function (board_map.h:
// both 0 XOR, both 1 AND, only SW1 at 1 OR, only SW2 at 1 NAND); once
// training is over they are the inputs again. A press during training
// stops it at once. Holding it for 3 s (from idle, after a failed run, or
// on from a press that stopped training) wipes the weights: fresh random
// weights on the pots and the saved image made invalid (one EEPROM byte),
// so the board stays untrained across power cycles until it trains again.
// Letting go after a wipe does nothing.
//
// Button (repo docs/usability-revision.md): A6 read as analog; below 1/4
// of full scale = pressed, above 3/4 = released, in between ignored; a
// state counts only after 20 ms stable; a press needs a release first, so
// a button held at power-on does nothing until it is let go (and doesn't
// wipe). During training it is polled only between completed free/nudged
// measurements.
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
constexpr uint16_t kSwitchHigh = 512;  // of 1023: X1/X2 above this = 1 (levels 204 and 819)
constexpr uint16_t kWipeHoldMs = 3000;  // hold SW3 this long to wipe the weights
}  // namespace ui

class Button {
 public:
  explicit Button(Hal& hal) : hal_(hal) {}
  // Take the current state as the starting point (held = must release).
  void begin();
  // 1 once for each new debounced press, -1 for each release, else 0.
  // Blocks up to 20 ms only when the reading has changed.
  int8_t edge();
  bool down() const { return down_; }
  // millis() when the current press was confirmed.
  uint32_t downAt() const { return downAt_; }

 private:
  int8_t state();  // 1 pressed, 0 released, -1 in between
  Hal& hal_;
  bool down_ = true;
  uint32_t downAt_ = 0;
};

class Controller : public TrainHooks {
 public:
  enum Mode : uint8_t { kIdle, kTraining };
  enum Light : uint8_t { kLightReady, kLightTrained, kLightFault };
  Controller(Hal& hal, Trainer& trainer, const Network& net)
      : hal_(hal), trainer_(trainer), net_(net), button_(hal) {}

  // After a passed self-test: load saved weights if any, then inference.
  void begin(const PostResult& post);
  // Call from loop(): a short press starts training when let go (also
  // after a failed run), a 3 s hold wipes; keeps the fault flash going.
  void poll();
  // Forget the weights: fresh random weights on the pots, saved image
  // made invalid, L steady on (untrained).
  void wipe(uint32_t seed);
  // Read the function off the switches, calibrate, train it from fresh
  // weights, then save / show / infer.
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
  uint8_t switchFunction();
  void sayFunction();
  void setLight(Light l);
  uint32_t seed();
  // What the press now held is for: none (held at power-on, or already
  // used for a wipe), start training when let go, or it stopped training.
  enum Press : uint8_t { kPressNone, kPressStart, kPressStop };
  Hal& hal_;
  Trainer& trainer_;
  const Network& net_;
  Button button_;
  Mode mode_ = kIdle;
  bool restored_ = false;
  bool trained_ = false;
  Light light_ = kLightReady;
  StatusLight flash_;  // fast flash while light_ is kLightFault
  bool flashOn_ = false;  // the L LED's state
  Press press_ = kPressNone;
};

}  // namespace eqprop
