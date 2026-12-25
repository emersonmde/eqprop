// Standalone use on the simulated board: the SW3 button (debounce, held
// at power-on, stop, hold to wipe), auto-stop, saving, the L LED states
// and inference; and the function picked by SW1/SW2.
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
// The functions SW1 and SW2 pick, written out here rather than read from
// the board map.
struct Pick {
  const char* name;
  bool sw1, sw2;
  bool (*answer)(bool x1, bool x2);
  const char* cases;  // the CASES line's samples
};
const Pick kXor = {"XOR", false, false, [](bool a, bool b) { return a != b; }, "00:0,01:300,10:300,11:0"};
const Pick kAnd = {"AND", true, true, [](bool a, bool b) { return a && b; }, "00:0,01:0,10:0,11:300"};
const Pick kOr = {"OR", true, false, [](bool a, bool b) { return a || b; }, "00:0,01:300,10:300,11:300"};
const Pick kNand = {"NAND", false, true, [](bool a, bool b) { return !(a && b); }, "00:300,01:300,10:300,11:0"};
const Pick* const kPicks[4] = {&kXor, &kAnd, &kOr, &kNand};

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
  bool eepromValid() { return eepromStatus() == store::kOk; }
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
  store::Status eepromStatus() {
    uint16_t taps[kMaxNetWeights];
    Calibration cal;
    uint8_t f;
    return WeightStore(b, net).load(taps, cal, f);
  }
  // Untrained: the comparator reads 0 for every input (01 and 10 wrong).
  bool zeroOnSwitches() {
    for (int x = 0; x < 4; x++)
      if (b.truePrediction(x & 2, x & 1) >= 0.132) return false;
    return true;
  }
  // Train to PASS from a short press, starting now.
  void pressAndTrain() {
    uint32_t t = b.millis();
    b.pressButton(t + 100, 150);
    runUntil(t + 400);
    TEST_ASSERT_EQUAL_STRING("PASS", doneResult().c_str());
  }
  bool xorOnSwitches() { return showsOnSwitches(kXor); }
  // The comparator gives this function's answer for every input.
  bool showsOnSwitches(const Pick& p) {
    for (int x = 0; x < 4; x++) {
      double v = b.truePrediction(x & 1, x & 2);
      if (p.answer(x & 1, x & 2) ? v <= 0.163 : v >= 0.132) return false;
    }
    return true;
  }
  // What the last FUNCTION line named, "" if there was none.
  std::string functionLine() {
    std::string out;
    for (const auto& l : b.lines())
      if (l.rfind("FUNCTION,", 0) == 0) out = l.substr(9);
    return out;
  }
};

// A new board (other noise) with this one's EEPROM, as after a power cycle.
void copyEeprom(Rig& to, Rig& from) {
  for (uint16_t a = 0; a < 64; a++) to.b.eepromWrite(a, from.b.eepromRead(a));
}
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
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,cleared"));  // 8 s held: no wipe either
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


// A short press starts training only once SW3 is let go, so that a hold
// can wipe instead.
void test_short_press_trains_on_release() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 1500);
  r.runUntil(t + 1500);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("MODE,training"));
  TEST_ASSERT_FALSE(r.b.led());  // L off while held
  r.runUntil(t + 1700);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
  TEST_ASSERT_EQUAL_STRING("PASS", r.doneResult().c_str());
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,cleared"));
}

// Held 3 s on a trained board: L off while held, steady on at 3 s, the
// saved image made invalid with one EEPROM write, fresh weights that
// show 0 for every input, and letting go does nothing.
void test_hold_wipes_trained_weights() {
  Rig r;
  r.boot();
  r.pressAndTrain();
  TEST_ASSERT_TRUE(r.eepromValid());
  TEST_ASSERT_TRUE(r.xorOnSwitches());
  uint32_t t = r.b.millis() + 100;
  uint32_t writes = r.b.eepromWrites();
  r.b.pressButton(t, 4500);
  r.runUntil(t + 2900);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_FALSE(r.b.led());
  r.runUntil(t + 3100);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_TRUE(r.b.led());
  TEST_ASSERT_EQUAL(Controller::kLightReady, r.app.light());
  TEST_ASSERT_EQUAL(store::kBadMarker, r.eepromStatus());
  TEST_ASSERT_EQUAL_UINT32(1, r.b.eepromWrites() - writes);
  TEST_ASSERT_TRUE(r.zeroOnSwitches());
  TEST_ASSERT_FALSE(r.b.inputsDriven());
  r.runUntil(t + 8000);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));  // the first run only
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_TRUE(r.b.led());
  TEST_ASSERT_FALSE(r.app.restoreSaved());  // 'r' finds nothing either
}

// A hold that starts during training stops it at once (as a short press
// does), then wipes once it has been held 3 s.
void test_hold_during_training_stops_then_wipes() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.b.pressButton(t + 100 + 6000, 5000);
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL_STRING("STOPPED", r.doneResult().c_str());
  // Stopped at the next case; the 3 s count from when the press was seen.
  uint32_t stop = r.b.millis();
  TEST_ASSERT_TRUE(stop < t + 6100 + 1000);
  r.runUntil(t + 6100 + 2900);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_FALSE(r.b.led());
  r.runUntil(stop + 3100);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_TRUE(r.b.led());
  TEST_ASSERT_FALSE(r.eepromValid());
  r.runUntil(t + 15000);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
}

// A stop press let go before 3 s: no wipe, and the L LED goes back to
// what the stopped run left (steady on if nothing was kept).
void test_stop_press_let_go_early_keeps_weights() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.b.pressButton(t + 100 + 6000, 1500);
  r.runUntil(t + 400);
  bool saved = r.linesWith("WEIGHTS,saved") == 1;
  r.runUntil(t + 6100 + 5000);
  TEST_ASSERT_EQUAL_UINT32(0, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("MODE,training"));
  TEST_ASSERT_EQUAL(!saved, r.b.led());
  TEST_ASSERT_EQUAL(saved, r.eepromValid());
}

// From the fast flash after a failed run, a hold wipes and stops the
// flash (L steady on); a short press still retries.
void test_hold_after_failed_run_wipes() {
  Rig r;
  r.boot();
  r.app.maxEpochs = 1;
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL(Controller::kLightFault, r.app.light());
  uint32_t t2 = r.b.millis() + 500;
  r.b.pressButton(t2, 3500);
  r.runUntil(t2 + 3100);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
  TEST_ASSERT_EQUAL(Controller::kLightReady, r.app.light());
  TEST_ASSERT_TRUE(r.b.led());
  uint32_t t3 = r.b.millis();
  r.runUntil(t3 + 2000);
  TEST_ASSERT_EQUAL_UINT32(0, r.ledEdgesSince(t3));  // no more flashing
  TEST_ASSERT_TRUE(r.b.led());
  r.app.maxEpochs = ui::kMaxEpochs;
  r.pressAndTrain();
  TEST_ASSERT_EQUAL_UINT32(2, r.linesWith("MODE,training"));
}

// Wipe, then power-cycle: the old trained image doesn't come back. The
// pots sit at their power-on mid-scale, which also shows 0 for every
// input. Then a short press trains to PASS and saves again.
void test_wipe_survives_power_cycle_then_trains() {
  Rig r;
  r.boot();
  r.pressAndTrain();
  r.app.wipe(42);  // as the serial 'c' does
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
  Config c;
  c.seed = 78;
  Rig r2(c);
  for (uint16_t a = 0; a < 64; a++) r2.b.eepromWrite(a, r.b.eepromRead(a));
  r2.boot();
  TEST_ASSERT_FALSE(r2.app.restored());
  TEST_ASSERT_EQUAL_UINT32(1, r2.linesWith("WEIGHTS,none,2"));
  TEST_ASSERT_EQUAL(Controller::kLightReady, r2.app.light());
  TEST_ASSERT_TRUE(r2.b.led());
  for (int p = 0; p < kNumPots; p++) TEST_ASSERT_EQUAL_UINT16(128, r2.b.wiper(p, 0));
  TEST_ASSERT_TRUE(r2.zeroOnSwitches());
  r2.pressAndTrain();
  TEST_ASSERT_TRUE(r2.eepromValid());
  TEST_ASSERT_TRUE(r2.xorOnSwitches());
}

// Each switch position trains its own function: the log names it, every
// case's L LED and CASES target are that function's, the trained board
// gives its answers with the switches as inputs again, and the weights
// come back as that function after a power cycle with the switches moved.
void test_switches_pick_the_function() {
  for (const Pick* p : kPicks) {
    Config c;
    c.switchX1 = p->sw1;
    c.switchX2 = p->sw2;
    Rig r(c);
    r.boot();
    TEST_ASSERT_EQUAL_STRING("", r.functionLine().c_str());
    size_t before = r.b.drives().size();
    r.pressAndTrain();
    TEST_ASSERT_EQUAL_STRING(p->name, r.functionLine().c_str());
    TEST_ASSERT_EQUAL_UINT32(1, r.linesWith((std::string("CASES,163,132,20,") + p->cases).c_str()));
    // Skip calibration's drives (LED off): from the first lit one on, every
    // drive is a training case.
    const auto& d = r.b.drives();
    size_t i = before;
    while (i < d.size() && !d[i].led) i++;
    size_t checked = 0;
    for (; i < d.size(); i++, checked++) TEST_ASSERT_EQUAL(p->answer(d[i].x1, d[i].x2), d[i].led);
    TEST_ASSERT_TRUE(checked > 40);
    TEST_ASSERT_TRUE(r.showsOnSwitches(*p));
    TEST_ASSERT_FALSE(r.b.inputsDriven());
    TEST_ASSERT_EQUAL_UINT16(p->sw1 ? 819 : 204, r.b.readInputSense(0));
    TEST_ASSERT_EQUAL_UINT16(p->sw2 ? 819 : 204, r.b.readInputSense(1));

    c.seed = 77;
    c.switchX1 = !p->sw1;
    Rig r2(c);
    copyEeprom(r2, r);
    r2.boot();
    TEST_ASSERT_TRUE(r2.app.restored());
    TEST_ASSERT_EQUAL_STRING(p->name, r2.functionLine().c_str());
    TEST_ASSERT_EQUAL(Controller::kLightTrained, r2.app.light());
    TEST_ASSERT_TRUE(r2.showsOnSwitches(*p));
    // Serial 'e' checks against the loaded function.
    EpochResult e;
    TEST_ASSERT_TRUE(r2.trainer.evaluate(e));
    r2.trainer.rest();
    TEST_ASSERT_TRUE(e.correct);
  }
}

// The switches count when SW3 is let go: moving them while it is held
// changes the pick, moving them during training or afterwards doesn't.
void test_switches_are_read_when_training_starts() {
  Rig r;
  r.boot();
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 1000);
  r.runUntil(t + 600);
  r.b.setSwitches(true, true);
  r.runUntil(t + 1500);
  TEST_ASSERT_EQUAL_STRING("PASS", r.doneResult().c_str());
  TEST_ASSERT_EQUAL_STRING("AND", r.functionLine().c_str());
  r.b.setSwitches(false, true);
  r.runUntil(r.b.millis() + 2000);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("FUNCTION,"));
  TEST_ASSERT_TRUE(r.showsOnSwitches(kAnd));
}

// Pressing again with the switches moved trains the new function over the
// old one. Stopped before it is right, nothing is saved: 'r' (and a power
// cycle) bring the old function back, name and all.
void test_other_function_replaces_or_leaves_the_saved_one() {
  Rig r;
  r.boot();
  r.pressAndTrain();  // XOR
  r.b.setSwitches(true, true);
  uint32_t t = r.b.millis();
  r.b.pressButton(t + 100, 150);
  r.b.pressButton(t + 100 + 5000, 300);  // two epochs in
  r.runUntil(t + 400);
  TEST_ASSERT_EQUAL_STRING("STOPPED", r.doneResult().c_str());
  TEST_ASSERT_EQUAL_STRING("AND", r.functionLine().c_str());
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,saved"));  // the XOR run's
  TEST_ASSERT_TRUE(r.app.restoreSaved());
  TEST_ASSERT_EQUAL_STRING("XOR", r.functionLine().c_str());
  TEST_ASSERT_TRUE(r.xorOnSwitches());
  r.runUntil(r.b.millis() + 1000);
  r.pressAndTrain();  // the switches still say AND
  TEST_ASSERT_TRUE(r.showsOnSwitches(kAnd));
  Rig r2;
  copyEeprom(r2, r);
  r2.boot();
  TEST_ASSERT_EQUAL_STRING("AND", r2.functionLine().c_str());
  TEST_ASSERT_TRUE(r2.showsOnSwitches(kAnd));
}

// Weights trained on XOR and saved by firmware 0.5.0 (this image is from a
// nominal simulated board running it) load and show XOR.
void test_xor_weights_from_0_5_0_still_load() {
  const uint8_t kOld[53] = {
      0x45, 0x51, 0x01, 0x10, 0xA6, 0x0B, 0xEC, 0x00, 0xF3, 0x00, 0xFB, 0x00, 0xFD, 0x00,
      0xF1, 0x00, 0xF1, 0x00, 0xFC, 0x00, 0xFC, 0x00, 0xFE, 0x00, 0xF0, 0x00, 0xF4, 0x00,
      0xFE, 0x00, 0xAB, 0x00, 0xFD, 0x00, 0xFE, 0x00, 0xE8, 0x00, 0x02, 0x00, 0x06, 0xE8,
      0x03, 0xC5, 0x09, 0xC4, 0x09, 0xF5, 0x01, 0xF5, 0x01, 0xB5, 0x49};
  Config c;
  c.switchX1 = c.switchX2 = true;  // where they sit doesn't matter here
  Rig r(c);
  for (uint16_t a = 0; a < sizeof kOld; a++) r.b.eepromWrite(a, kOld[a]);
  r.boot();
  TEST_ASSERT_TRUE(r.app.restored());
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,restored,0"));
  TEST_ASSERT_EQUAL_STRING("XOR", r.functionLine().c_str());
  TEST_ASSERT_TRUE(r.xorOnSwitches());
}

// The 3 s hold forgets any function's weights, for good, and the next
// press trains whatever the switches say then.
void test_wipe_then_another_function() {
  for (const Pick* p : kPicks) {
    Config c;
    c.switchX1 = p->sw1;
    c.switchX2 = p->sw2;
    Rig r(c);
    r.boot();
    r.pressAndTrain();
    uint32_t t = r.b.millis();
    r.b.pressButton(t + 100, 3500);
    r.runUntil(t + 5000);
    TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("WEIGHTS,cleared"));
    TEST_ASSERT_EQUAL(store::kBadMarker, r.eepromStatus());
    TEST_ASSERT_TRUE(r.zeroOnSwitches());
    Rig r2;
    copyEeprom(r2, r);
    r2.boot();
    TEST_ASSERT_FALSE(r2.app.restored());
    TEST_ASSERT_EQUAL_STRING("", r2.functionLine().c_str());
    TEST_ASSERT_TRUE(r2.zeroOnSwitches());
    r2.b.setSwitches(!p->sw1, !p->sw2);
    r2.pressAndTrain();
    for (const Pick* q : kPicks)
      if (q->sw1 != p->sw1 && q->sw2 != p->sw2) {
        TEST_ASSERT_EQUAL_STRING(q->name, r2.functionLine().c_str());
        TEST_ASSERT_TRUE(r2.showsOnSwitches(*q));
      }
  }
}

// The ADC drops out during calibration, which leaves the inputs driven to
// 00. The retry still reads the switches, not the Nano's own drive.
void test_retry_after_failed_calibration_reads_the_switches() {
  uint32_t t;
  {
    Rig probe;
    probe.boot();
    t = probe.b.millis();
  }
  Config c;
  c.switchX1 = c.switchX2 = true;
  c.adcLostAtMs = t + 300;   // SW3 let go at 250: calibration has begun
  c.adcBackAtMs = t + 3000;
  Rig r(c);
  r.boot();
  r.b.pressButton(t + 100, 150);
  r.runUntil(t + 2000);
  TEST_ASSERT_EQUAL_UINT32(1, r.linesWith("TRAIN,done,0,FAIL,calibration"));
  TEST_ASSERT_TRUE(r.b.inputsDriven());  // what this test is about
  r.b.pressButton(t + 4000, 150);
  r.runUntil(t + 4300);
  TEST_ASSERT_EQUAL_STRING("PASS", r.doneResult().c_str());
  TEST_ASSERT_EQUAL_STRING("AND", r.functionLine().c_str());
  TEST_ASSERT_TRUE(r.showsOnSwitches(kAnd));
}

// A serial 't' reads the switches too (it calls train() directly).
void test_serial_train_reads_the_switches() {
  Config c;
  c.switchX2 = true;
  Rig r(c);
  r.boot();
  TEST_ASSERT_TRUE(r.app.train(5).passed);
  TEST_ASSERT_EQUAL_STRING("NAND", r.functionLine().c_str());
  TEST_ASSERT_TRUE(r.showsOnSwitches(kNand));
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
  RUN_TEST(test_short_press_trains_on_release);
  RUN_TEST(test_hold_wipes_trained_weights);
  RUN_TEST(test_hold_during_training_stops_then_wipes);
  RUN_TEST(test_stop_press_let_go_early_keeps_weights);
  RUN_TEST(test_hold_after_failed_run_wipes);
  RUN_TEST(test_wipe_survives_power_cycle_then_trains);
  RUN_TEST(test_switches_pick_the_function);
  RUN_TEST(test_switches_are_read_when_training_starts);
  RUN_TEST(test_other_function_replaces_or_leaves_the_saved_one);
  RUN_TEST(test_xor_weights_from_0_5_0_still_load);
  RUN_TEST(test_wipe_then_another_function);
  RUN_TEST(test_retry_after_failed_calibration_reads_the_switches);
  RUN_TEST(test_serial_train_reads_the_switches);
  return UNITY_END();
}
