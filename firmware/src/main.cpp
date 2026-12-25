// EqProp XOR board firmware, features 1-4 (self-test, training, standalone
// use, training log).
//
// At power-on the Nano checks the rail, the ADC, all 8 pots, the input
// muxes, both pumps and the analog nodes (about 3 seconds). After a pass,
// weights saved by an earlier training run are loaded, so SW1/SW2 and the
// green LEDs show the trained function straight away.
//
// The L LED (one meaning per state, see controller.h):
//   steady on      self-test passed, nothing trained yet: press SW3
//   off            trained weights loaded: SW1/SW2 drive the inputs
//   during training  the expected answer for the case being measured
//                  (on = 1); the green LEDs show the network's answer
//   3 slow blinks  training just passed (then off)
//   fast flashing  something is wrong: plug into the Mac and open the
//                  serial monitor (115200 baud). A self-test fault stops
//                  everything; a failed training run (epoch limit, ADC
//                  lost) waits for SW3 to retry.
//
// LEARN/STOP (SW3): a short press when not training trains from fresh
// weights, starting when it is let go. SW1 and SW2 pick what it learns by
// where they sit then: both 0 XOR, both 1 AND, only SW1 at 1 OR, only SW2
// at 1 NAND. Afterwards they are the inputs again. A press while training
// stops it (the best weights stay, and are saved if they got every case
// right). Training stops by itself once all four cases are right with
// margin, and saves the weights. Holding SW3 for 3 seconds wipes the
// weights (L goes off while held, then steady on): fresh random weights,
// nothing saved, so the board stays untrained until it trains again.
//
// Serial (optional): t = train, e = measure the four cases, r = reload
// the saved weights, c = wipe them like a 3 s hold. Progress prints as
// CSV (README).
//
// Safe state first: before anything else, every chip select goes high,
// both pumps are set to (about) zero current, the pots keep their
// power-on mid-scale taps, and the input switches stay in control of
// X1/X2. If the self-test fails, the board stays like that: nothing
// else runs.
#include <Arduino.h>

#include "blink.h"
#include "board_map.h"
#include "controller.h"
#include "drivers.h"
#include "hal_arduino.h"
#include "report.h"
#include "self_test.h"
#include "trainer.h"

namespace {
ArduinoHal hal;
eqprop::StatusLight light;  // self-test result until the controller starts
bool ledState = false;
eqprop::PostResult post;
eqprop::Network net;

// Kept out of loop(), like the trainer's large functions (trainer_impl.h).
EQ_NOINLINE void evaluate(eqprop::Trainer& trainer) {
  eqprop::EpochResult r;
  bool ok = trainer.evaluate(r);
  trainer.rest();
  eqprop::Line l;
  l.str(EQ_FS("EVAL"));
  for (uint8_t i = 0; i < net.nSamples; i++) l.chr(',').i32(r.predUv[i] / 1000);
  l.chr(',').str(ok && r.correct ? EQ_FS("PASS") : EQ_FS("-"));
  hal.println(l.c_str());
}
}  // namespace

void setup() {
  hal.begin();
  {
    // The MCP4822 powers up shut down (output 500k to ground), which
    // makes both pumps pull about 5 uA out of YP and YN. Set both to
    // 2500 codes = 2.5 V = V_MID_PUMP at a 5.0 V rail: near zero current.
    // The self-test then measures the exact zero for this board.
    eqprop::Dac dac(hal);
    dac.write(eqprop::kDacYP, 2500);
    dac.write(eqprop::kDacYN, 2500);
  }
  Serial.begin(115200);
  // Let the references (1 uF filters) and the USB-C soft start settle.
  delay(250);
  Serial.println(F("EQPROP,firmware,0.6.0,function-picker"));
  eqprop::SelfTest test(hal);
  post = test.run();
  light.start(post.passed(), millis());
  ledState = light.ledOn(millis());
  hal.setLed(ledState);
  net = eqprop::loadP(&eqprop::kBoardNetwork);
}

void loop() {
  static eqprop::Trainer trainer(hal);
  static eqprop::Controller app(hal, trainer, net);
  if (!post.passed()) {
    // Failed board: flash and stay in the safe state.
    bool on = light.ledOn(millis());
    if (on != ledState) hal.setLed(ledState = on);
    return;
  }
  static bool started = false;
  if (!started) {
    started = true;
    app.begin(post);  // sets the L LED: off if weights loaded, else steady on
  }
  app.poll();
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 't') app.train(millis());
    if (c == 'e') evaluate(trainer);
    if (c == 'r') app.restoreSaved();
    if (c == 'c') app.wipe(millis());
  }
}
