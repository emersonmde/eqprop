// Standalone use on the simulated board: the SW3 button (debounce, held
// at power-on, stop), auto-stop, saving, the L LED states and inference.
#include <stdio.h>

#include <stdlib.h>

#include <string>
#include <vector>
#include <unity.h>

#include "board_map.h"
#include "controller.h"
#include "self_test.h"
#include "sim_board.h"
#include "trainer.h"
#include "weights_store.h"

using namespace eqprop;
using sim::Board;
using sim::Config;

void setUp() {}
void tearDown() {}

namespace {
// One board with its firmware objects, run like setup() + loop().
struct Rig {
  Board b;
  Network net;
  Trainer trainer;
  Controller app;
  PostResult post;
  uint32_t trainCalls = 0;
  explicit Rig(const Config& c = Config())
      : b(c), net(loadP(&kBoardNetwork)), trainer(b), app(b, trainer, net) {}
  void boot() {
    post = SelfTest(b).run();
    TEST_ASSERT_TRUE(post.passed());
    app.begin(post);
  }
  // loop() until the given time, polling every 5 ms when idle.
  void runUntil(uint32_t ms) {
    while (b.millis() < ms) {
      app.poll();
      b.delayMs(5);
    }
  }
  bool eepromValid() {
    uint16_t taps[kMaxNetWeights];
    Calibration cal;
    return WeightStore(b, net).load(taps, cal) == store::kOk;
  }
  size_t linesWith(const char* text) {
    size_t n = 0;
    for (const auto& l : b.lines()) n += l.find(text) != std::string::npos;
    return n;
  }
  // The TRAIN,done line's result (PASS, STOPPED or FAIL), "" if none.
  std::string doneResult() {
    std::string out;
    for (const auto& l : b.lines())
      if (l.rfind("TRAIN,done,", 0) == 0) out = l.substr(l.rfind(',') + 1);
    return out;
  }
  // Count L LED changes after `from` (board time).
  size_t ledEdgesSince(uint32_t from) {
    size_t n = 0;
    for (const auto& e : b.ledLog()) n += e.ms > from;
    return n;
  }
  bool xorOnSwitches() {
    return b.truePrediction(false, false) < 0.132 && b.truePrediction(true, false) > 0.163 &&
           b.truePrediction(false, true) > 0.163 && b.truePrediction(true, true) < 0.132;
  }
};
}  // namespace

void test_no_press_no_training() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.runUntil(t + 5000);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("MODE,training"));
  TEST_ASSERT_FALSE(r.app.trainedSinceBoot());
  // Nothing trained: L LED steady on (press SW3 to train).
  TEST_ASSERT_EQUAL(Controller::kLightReady, r.app.light());
  TEST_ASSERT_TRUE(r.b.led());
  TEST_ASSERT_EQUAL_UINT32(0, r.ledEdgesSince(t));
}

// A button held at power-on starts nothing until it is let go and pressed again.
void test_held_at_power_on() {
  Rig r;
  r.b.holdButtonAtPowerOn(8000);
  r.boot();
  r.runUntil(9000);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("MODE,training"));
  r.b.pressButton(9500, 200);
  r.runUntil(9800);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
}

// Glitches shorter than 20 ms and readings between the thresholds are ignored.
void test_glitch_and_midscale_ignored() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 10);
  r.runUntil(t + 1000);
  r.b.buttonRawOverride = 500;  // half way: neither pressed nor released
  r.runUntil(t + 2000);
  r.b.buttonRawOverride = 0xFFFF;
  r.runUntil(t + 3000);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("MODE,training"));
}

// One bouncy press starts training once, trains to XOR, saves, blinks
// three times, then leaves the L LED off and SW1/SW2 in charge.
void test_press_trains_saves_and_switches_to_inference() {
  Rig r;
  r.boot();
  TEST_ASSERT_FALSE(r.app.restored());
  TEST_ASSERT_FALSE(r.eepromValid());
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150, 4);
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("TRAIN,done"));
  TEST_ASSERT_EQUAL_STRING("PASS", r.doneResult().c_str());
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,saved"));
  TEST_ASSERT_TRUE(r.eepromValid());
  TEST_ASSERT_EQUAL(Controller::kIdle, r.app.mode());
  TEST_ASSERT_FALSE(r.b.inputsDriven());
  TEST_ASSERT_FALSE(r.b.led());
  TEST_ASSERT_EQUAL(Controller::kLightTrained, r.app.light());
  TEST_ASSERT_TRUE(r.xorOnSwitches());

  // Pass pattern: the last six LED edges are on/off three times, 400 ms each.
  const auto& log = r.b.ledLog();
  TEST_ASSERT_TRUE(log.size() >= 6);
  for (size_t i = log.size() - 6; i < log.size(); i++) {
    TEST_ASSERT_EQUAL((i - (log.size() - 6)) % 2 == 0, log[i].on);
    if (i > log.size() - 6) TEST_ASSERT_EQUAL_UINT32(400, log[i].ms - log[i - 1].ms);
  }
  printf("  trained in %u s of board time\n", (unsigned)((r.b.millis() - t) / 1000));
}

// While training, every case is driven with the L LED showing its expected
// answer (on = 1, i.e. X1 xor X2).
void test_led_shows_expected_answer() {
  Rig r;
  r.boot();
  size_t before = r.b.drives().size();
  r.app.train(5);
  const auto& d = r.b.drives();
  size_t checked = 0;
  for (size_t i = before; i < d.size(); i++) {
    // Calibration only drives 00 and 11 with the LED off, which also fits.
    TEST_ASSERT_EQUAL(d[i].x1 != d[i].x2, d[i].led);
    checked++;
  }
  TEST_ASSERT_TRUE(checked > 40);
}

// A press during training stops it at the next case; the best weights so
// far stay, nothing is saved unless they already got every case right.
void test_press_while_training_stops() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.b.pressButton(t + 100 + 6000, 300);  // a few epochs in
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL_STRING("STOPPED", r.doneResult().c_str());
  TEST_ASSERT_EQUAL(Controller::kIdle, r.app.mode());
  TEST_ASSERT_FALSE(r.b.inputsDriven());
  // Saved (every case right) = trained, L LED off; otherwise steady on.
  bool saved = r.linesWith("WEIGHTS,saved") == 1;
  TEST_ASSERT_EQUAL(saved ? Controller::kLightTrained : Controller::kLightReady, r.app.light());
  TEST_ASSERT_EQUAL(!saved, r.b.led());
  // Stopped within one case of the press (a case takes well under a second).
  TEST_ASSERT_TRUE(r.b.millis() < t + 100 + 6000 + 1000);
  TEST_ASSERT_EQUAL(r.linesWith("WEIGHTS,saved") == 1, r.eepromValid());
  // The stop press must not also start a new run.
  r.runUntil(r.b.millis() + 3000);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
}

// A second press after a finished run trains again from fresh weights.
void test_second_press_retrains() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.runUntil(t + 400);
  uint32_t t2 = r.b.millis();
  r.b.pressButton(t2 + 500, 150);
  r.runUntil(t2 + 800);
  TEST_ASSERT_EQUAL_UINT32(2, r.linesWith("MODE,training"));
  TEST_ASSERT_EQUAL_UINT32(2, r.linesWith("WEIGHTS,saved"));
}

// Power-cycle: the next boot restores the saved weights and shows XOR on
// the switches without training.
void test_power_cycle_restores() {
  Rig r;
  r.boot();
  r.app.train(11);
  TEST_ASSERT_TRUE(r.eepromValid());
  Config c;
  c.seed = 77;
  Rig r2(c);
  for (uint16_t a = 0; a < 64; a++) r2.b.eepromWrite(a, r.b.eepromRead(a));
  r2.boot();
  TEST_ASSERT_TRUE(r2.app.restored());
  TEST_ASSERT_FALSE(r2.b.inputsDriven());
  // Same light as right after a training pass: off, inference.
  TEST_ASSERT_EQUAL(Controller::kLightTrained, r2.app.light());
  TEST_ASSERT_FALSE(r2.b.led());
  TEST_ASSERT_TRUE(r2.xorOnSwitches());
}

// A run that hits the epoch limit without passing: FAIL with the reason,
// nothing saved, L LED flashing fast (5 per second, not blocking), and a
// SW3 press retries.
void test_epoch_limit_flashes_and_press_retries() {
  Rig r;
  r.boot();
  r.app.maxEpochs = 1;  // two correct epochs in a row are needed to pass
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("TRAIN,done,1,FAIL,epoch-limit"));
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,saved"));
  TEST_ASSERT_FALSE(r.eepromValid());
  TEST_ASSERT_EQUAL(Controller::kLightFault, r.app.light());
  TEST_ASSERT_FALSE(r.b.inputsDriven());
  uint32_t t2 = r.b.millis();
  r.runUntil(t2 + 2000);
  size_t edges = r.ledEdgesSince(t2);
  TEST_ASSERT_TRUE(edges >= 18 && edges <= 21);  // 100 ms on, 100 ms off

  r.app.maxEpochs = ui::kMaxEpochs;
  uint32_t t3 = r.b.millis();
  r.b.pressButton(t3 + 100, 150);
  r.runUntil(t3 + 400);
  TEST_ASSERT_EQUAL_UINT32(2, r.linesWith("MODE,training"));
  TEST_ASSERT_EQUAL_STRING("PASS", r.doneResult().c_str());
  TEST_ASSERT_EQUAL(Controller::kLightTrained, r.app.light());
  TEST_ASSERT_FALSE(r.b.led());
  // No flash edges after the pass blinks.
  uint32_t t4 = r.b.millis();
  r.runUntil(t4 + 2000);
  TEST_ASSERT_EQUAL_UINT32(0, r.ledEdgesSince(t4));
}

// The ADC stops answering mid-training (stuck bus: each I2C call times
// out): the run ends as FAIL,measurement instead of hanging, the L LED
// flashes, and nothing is saved.
void test_adc_lost_while_training_fails_without_hanging() {
  Config c;
  Rig r(c);
  r.boot();
  uint32_t t = r.b.millis();
  // Rebuild with the fault set from a few seconds into training.
  Config c2;
  c2.adcLostAtMs = t + 5000;
  Rig r2(c2);
  r2.boot();
  r2.b.pressButton(t + 100, 150);
  r2.runUntil(t + 400);
  TEST_ASSERT_EQUAL_UINT32(1, r2.linesWith("FAIL,measurement"));
  TEST_ASSERT_EQUAL(Controller::kLightFault, r2.app.light());
  TEST_ASSERT_FALSE(r2.eepromValid());
  TEST_ASSERT_TRUE(r2.b.millis() < t + 5000 + 2000);
}

// Training log for the plot script: one CASES line per run, then one
// EPOCH line per epoch, numbered from 1, each with the settings and a
// value and right/wrong flag per case; the flags of the last epoch of a
// pass are all 1.
void test_training_log_lines() {
  Rig r;
  r.boot();
  r.app.train(3);
  std::vector<std::string> epochs;
  size_t cases = 0;
  for (const auto& l : r.b.lines()) {
    if (l.rfind("EPOCH,", 0) == 0) epochs.push_back(l);
    if (l.rfind("CASES,", 0) == 0) {
      cases++;
      TEST_ASSERT_EQUAL_STRING("CASES,163,132,20,00:0,01:300,10:300,11:0", l.c_str());
    }
  }
  TEST_ASSERT_EQUAL_UINT32(1, cases);
  TEST_ASSERT_TRUE(epochs.size() >= 2);
  for (size_t i = 0; i < epochs.size(); i++) {
    const std::string& l = epochs[i];
    int commas = 0;
    for (char ch : l) commas += ch == ',';
    TEST_ASSERT_EQUAL_INT_MESSAGE(5 + 2 * 4, commas, l.c_str());
    TEST_ASSERT_TRUE(l.size() <= Line::kCapacity);
    TEST_ASSERT_EQUAL_UINT32(i + 1, strtoul(l.c_str() + 6, nullptr, 10));
  }
  const std::string& last = epochs.back();
  // Every second field from the 7th on is a flag; all 1 on the passing epoch.
  std::vector<std::string> f;
  size_t a = 0;
  for (size_t b; (b = last.find(',', a)) != std::string::npos; a = b + 1) f.push_back(last.substr(a, b - a));
  f.push_back(last.substr(a));
  TEST_ASSERT_EQUAL_UINT32(14, f.size());
  for (size_t k = 7; k < f.size(); k += 2) TEST_ASSERT_EQUAL_STRING("1", f[k].c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_no_press_no_training);
  RUN_TEST(test_held_at_power_on);
  RUN_TEST(test_glitch_and_midscale_ignored);
  RUN_TEST(test_press_trains_saves_and_switches_to_inference);
  RUN_TEST(test_led_shows_expected_answer);
  RUN_TEST(test_press_while_training_stops);
  RUN_TEST(test_second_press_retrains);
  RUN_TEST(test_power_cycle_restores);
  RUN_TEST(test_epoch_limit_flashes_and_press_retries);
  RUN_TEST(test_adc_lost_while_training_fails_without_hanging);
  RUN_TEST(test_training_log_lines);
  return UNITY_END();
}
