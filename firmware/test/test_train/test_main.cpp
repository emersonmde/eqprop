// Calibration and EqProp training against the simulated board: XOR must be
// learned across part tolerances, and calibration must follow the board.
#include <stdio.h>
#include <stdlib.h>
#include <unity.h>

#include <string>
#include <vector>

#include "board_map.h"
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
const bool kVerbose = getenv("TRAIN_VERBOSE") != nullptr;
constexpr uint16_t kMaxEpochs = 3000;
constexpr uint16_t kReasonableEpochs = 1000;  // every listed case should pass well inside this
constexpr uint16_t kLogEvery = 25;

struct Outcome {
  TrainResult res;
  Calibration cal;
  double truePred[4];
  uint32_t simMs;
};

Network boardNet() { return loadP(&kBoardNetwork); }

Outcome runTraining(const Config& c, uint32_t weightSeed = 1, const char* label = "") {
  Board b(c);
  SelfTest post(b);
  PostResult pr = post.run();
  TEST_ASSERT_TRUE_MESSAGE(pr.passed(), "self-test failed");
  size_t from = b.lines().size();
  uint32_t t0 = b.millis();
  Trainer t(b);
  t.begin(pr);
  TEST_ASSERT_TRUE(t.calibrate());
  t.randomizeWeights(weightSeed);
  Outcome o;
  o.res = t.run(kMaxEpochs, kLogEvery);
  o.cal = t.calibration();
  o.simMs = b.millis() - t0;
  o.truePred[0] = b.truePrediction(false, false);
  o.truePred[1] = b.truePrediction(true, false);
  o.truePred[2] = b.truePrediction(false, true);
  o.truePred[3] = b.truePrediction(true, true);
  printf("  %-28s %s after %4u epochs  loss %.5f  settle %u ms  avg %u  nudge %u nA  noise %u uV  "
         "%.1f min  true mV %.0f %.0f %.0f %.0f\n",
         label, o.res.passed ? "PASS" : "FAIL", o.res.epochs, o.res.last.loss, o.cal.settleMs,
         o.cal.navg, o.cal.nudgeNa, o.cal.noiseUv, o.simMs / 60000.0, o.truePred[0] * 1e3,
         o.truePred[1] * 1e3, o.truePred[2] * 1e3, o.truePred[3] * 1e3);
  if (kVerbose || !o.res.passed) {
    for (size_t i = from; i < b.lines().size(); i++) printf("    %s\n", b.lines()[i].c_str());
  }
  return o;
}

// XOR learned: trainer says so, and the noiseless prediction clears the
// comparator thresholds (163 mV / 132 mV) by the margin the trainer aims
// for (30 mV, measured with noise; 25 mV of it must be real).
constexpr double kTrueMarginV = 0.025;
void expectXor(const Config& c, const char* label, uint32_t weightSeed = 1) {
  Outcome o = runTraining(c, weightSeed, label);
  TEST_ASSERT_TRUE(o.res.passed);
  TEST_ASSERT_TRUE(o.res.epochs <= kReasonableEpochs);
  TEST_ASSERT_TRUE(o.res.last.marginUv >= train::kGoodMarginMv * 1000);
  TEST_ASSERT_TRUE(o.truePred[0] < 0.132 - kTrueMarginV);
  TEST_ASSERT_TRUE(o.truePred[1] > 0.163 + kTrueMarginV);
  TEST_ASSERT_TRUE(o.truePred[2] > 0.163 + kTrueMarginV);
  TEST_ASSERT_TRUE(o.truePred[3] < 0.132 - kTrueMarginV);
}

// Smallest margin past the thresholds in an EPOCH line (cases 00, 01, 10,
// 11 = low, high, high, low), in mV; sets *allRight from the 0/1 flags.
double epochMarginMv(const std::string& line, bool* allRight) {
  double p[4];
  int ok[4];
  unsigned ep, settle, navg, nudge;
  double loss;
  int n = sscanf(line.c_str(), "EPOCH,%u,%lf,%u,%u,%u,%lf,%d,%lf,%d,%lf,%d,%lf,%d", &ep, &loss, &settle,
                 &navg, &nudge, &p[0], &ok[0], &p[1], &ok[1], &p[2], &ok[2], &p[3], &ok[3]);
  TEST_ASSERT_EQUAL_INT(13, n);
  *allRight = ok[0] && ok[1] && ok[2] && ok[3];
  double m = 132 - p[0];
  if (p[1] - 163 < m) m = p[1] - 163;
  if (p[2] - 163 < m) m = p[2] - 163;
  if (132 - p[3] < m) m = 132 - p[3];
  return m;
}

// Runs nominal training with one EPOCH line per epoch; returns the epoch
// first right on all four cases and the margin of each epoch.
struct MarginRun {
  TrainResult res;
  unsigned firstRight = 0;
  std::vector<double> marginMv;  // [epoch - 1]
};
MarginRun runForMargin(int16_t goodMarginMv, uint32_t weightSeed) {
  Board b{Config()};
  PostResult pr = SelfTest(b).run();
  Trainer t(b);
  t.begin(pr);
  TEST_ASSERT_TRUE(t.calibrate());
  t.randomizeWeights(weightSeed);
  t.goodMarginMv = goodMarginMv;
  size_t from = b.lines().size();
  MarginRun m;
  m.res = t.run(kMaxEpochs, 1);
  for (size_t i = from; i < b.lines().size(); i++) {
    if (b.lines()[i].rfind("EPOCH,", 0) != 0) continue;
    bool right;
    m.marginMv.push_back(epochMarginMv(b.lines()[i], &right));
    if (right && !m.firstRight) m.firstRight = m.marginMv.size();
  }
  TEST_ASSERT_EQUAL_UINT(m.res.epochs, m.marginMv.size());
  // The kept weights are the last epoch's, and still right.
  EpochResult e;
  TEST_ASSERT_TRUE(t.evaluate(e));
  TEST_ASSERT_TRUE(e.correct);
  printf("  margin goal %d mV, seed %u: %s, first right at epoch %u, passed at %u, margins %.1f %.1f mV\n",
         goodMarginMv, weightSeed, m.res.passed ? "PASS" : "FAIL", m.firstRight, m.res.epochs,
         m.marginMv.size() > 1 ? m.marginMv[m.marginMv.size() - 2] : 0.0, m.marginMv.back());
  return m;
}
}  // namespace

// MCP4251 with W tied to B (DS22060): tap 0 is the series resistor plus
// R_AB, the top tap the series resistor plus R_W in parallel with R_AB.
void test_weight_resistance_matches_datasheet() {
  const Network n = TargetBoard::net();
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 102490.0f, tapResistance(n.rSeries, n.rWiper, n.rPotNominal, n.maxTap, 0));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 2564.94f, tapResistance(n.rSeries, n.rWiper, n.rPotNominal, n.maxTap, 256));
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 52564.89f, tapResistance(n.rSeries, n.rWiper, n.rPotNominal, n.maxTap, 128));
  // One tap above B the wiper shunts 390.6 ohm: 75 || 390.6 = 62.9 ohm.
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 2490.0f + 100000.0f - 390.625f + 62.92f,
                           tapResistance(n.rSeries, n.rWiper, n.rPotNominal, n.maxTap, 1));
  for (uint16_t t = 0; t <= n.maxTap; t++) {
    TEST_ASSERT_EQUAL_UINT16(t, conductanceToTap(n, tapToConductance(n, t)));
    if (t) TEST_ASSERT_TRUE(tapToConductance(n, t) > tapToConductance(n, t - 1));
  }
  TEST_ASSERT_EQUAL_UINT16(0, conductanceToTap(n, 1e-6f));     // below tap 0
  TEST_ASSERT_EQUAL_UINT16(256, conductanceToTap(n, 1e-3f));   // above the top tap
  TEST_ASSERT_EQUAL_UINT16(0, conductanceToTap(n, 0.0f));
}

void test_nominal() { expectXor(Config(), "nominal"); }

void test_other_starting_weights() {
  for (uint32_t s = 2; s <= 4; s++) {
    char label[32];
    snprintf(label, sizeof label, "nominal, weight seed %u", s);
    expectXor(Config(), label, s);
  }
}

void test_pots_low_and_high() {
  Config lo;
  for (double& r : lo.rab) r = 80e3;
  expectXor(lo, "pots 80k");
  Config hi;
  for (double& r : hi.rab) r = 120e3;
  expectXor(hi, "pots 120k");
  Config mixed;
  for (int i = 0; i < 8; i++) mixed.rab[i] = (i % 2) ? 115e3 : 85e3;
  expectXor(mixed, "pots mixed 85k/115k");
}

void test_diodes() {
  Config tight;
  tight.diodeIs = 3e-8;
  expectXor(tight, "diodes Is x0.3");
  Config leaky;
  leaky.diodeIs = 3e-7;
  expectXor(leaky, "diodes Is x3");
}

void test_rail_and_references() {
  Config low;
  low.rail = 4.75;
  expectXor(low, "rail 4.75 V");
  Config high;
  high.rail = 5.1;
  expectXor(high, "rail 5.1 V");
  Config refs;
  refs.vLowErr = 0.02;
  refs.vHighErr = -0.02;
  refs.vMidPumpErr = 0.01;
  expectXor(refs, "references off 1-2%");
}

void test_pump_strength() {
  Config weak;
  weak.pumpGain = 0.6;
  expectXor(weak, "pumps 0.6x");
  Config strong;
  strong.pumpGain = 1.6;
  expectXor(strong, "pumps 1.6x");
}

void test_noisy_adc() {
  Config c;
  c.adcNoiseLsb = 1.0;
  Outcome o = runTraining(c, 1, "ADC noise 1 LSB");
  TEST_ASSERT_TRUE(o.res.passed);
  TEST_ASSERT_TRUE(o.cal.navg > 4);
}

// Less ADC noise than the self-test wants (it warns): training still
// works on the simulated board, a little slower without the dither.
void test_low_noise_adc() {
  for (double lsb : {0.0, 0.1}) {
    Config c;
    c.adcNoiseLsb = lsb;
    char label[32];
    snprintf(label, sizeof label, "ADC noise %.1f LSB", lsb);
    expectXor(c, label);
  }
}

// U17 buffer offsets reach the ADC and the comparator alike, so the
// trainer's pass check and the LEDs agree without subtracting anything:
// expectXor checks the comparator's view (truePrediction, offsets in).
void test_buffer_offsets() {
  const double kOff[3][4] = {{0, 0, 1.6e-3, -1.6e-3},   // datasheet worst case, opposite signs
                             {1.6e-3, -1.6e-3, 0, 0},   // hidden-node buffers only
                             {0, 0, 10e-3, 0}};         // far beyond the datasheet
  const char* kLabel[3] = {"YP/YN buffers +-1.6 mV", "H1/H2 buffers +-1.6 mV", "YP buffer +10 mV"};
  for (int i = 0; i < 3; i++) {
    Config c;
    for (int n = 0; n < 4; n++) c.bufferOffset[n] = kOff[i][n];
    expectXor(c, kLabel[i]);
  }
}

void test_slow_settling() {
  Config c;
  c.settleTauMs = 8;
  Outcome o = runTraining(c, 1, "settle tau 8 ms");
  TEST_ASSERT_TRUE(o.res.passed);
  // 3 time constants to reach the band at least.
  TEST_ASSERT_TRUE(o.cal.settleMs >= 24);
}

// Calibration by itself: averaging follows the noise, settling follows tau.
void test_calibration_tracks_board() {
  uint16_t lastSettle = 0;
  for (double tau : {0.3, 3.0, 20.0}) {
    Config c;
    c.settleTauMs = tau;
    Board b(c);
    PostResult pr = SelfTest(b).run();
    Trainer t(b);
    t.begin(pr);
    TEST_ASSERT_TRUE(t.calibrate());
    printf("  tau %.1f ms -> settle %u ms\n", tau, t.calibration().settleMs);
    TEST_ASSERT_TRUE(t.calibration().settleMs >= lastSettle);
    TEST_ASSERT_TRUE(t.calibration().settleMs >= 2 * tau);
    lastSettle = t.calibration().settleMs;
  }
  uint8_t lastAvg = 0;
  for (double n : {0.1, 1.0, 3.0}) {
    Config c;
    c.adcNoiseLsb = n;
    Board b(c);
    PostResult pr = SelfTest(b).run();
    Trainer t(b);
    t.begin(pr);
    TEST_ASSERT_TRUE(t.calibrate());
    printf("  noise %.1f LSB -> %u uV, avg %u, nudge %u nA\n", n, t.calibration().noiseUv,
           t.calibration().navg, t.calibration().nudgeNa);
    TEST_ASSERT_TRUE(t.calibration().navg >= lastAvg);
    TEST_ASSERT_TRUE(t.calibration().navg <= train::kNavgMax);
    lastAvg = t.calibration().navg;
  }
  // A noisy ADC gets the most averaging allowed and the bigger nudge.
  TEST_ASSERT_EQUAL_UINT8(train::kNavgMax, lastAvg);
}

// Weights that the nominal board rarely trains out of: from here XOR gets
// stuck with the 10 case wrong (found by search, full-range taps). ADC
// noise frees it within 3000 epochs on about 15 noise seeds in 100, so
// the no-restart test tries five seeds and needs at least one stuck run.
// With restarts on it starts again and passes.
const uint16_t kStuckTaps[16] = {52, 88, 231, 228, 252, 7, 2, 244, 241, 62, 105, 50, 78, 228, 248, 157};

void test_stuck_start_fails_without_restart() {
  int stuck = 0;
  for (uint32_t seed = 1; seed <= 5; seed++) {
    Config c;
    c.seed = seed;
    Board b{c};
    PostResult pr = SelfTest(b).run();
    Trainer t(b);
    t.begin(pr);
    TEST_ASSERT_TRUE(t.calibrate());
    t.maxRestarts = 0;
    t.setTaps(kStuckTaps);
    TrainResult r = t.run(kMaxEpochs, 0);
    printf("  stuck start, no restart, noise seed %u: %s after %u epochs, mask %u\n", seed,
           r.passed ? "PASS" : "FAIL", r.epochs, r.last.okMask);
    TEST_ASSERT_EQUAL_UINT8(0, r.restarts);  // never starts again with restarts off
    if (!r.passed) {
      TEST_ASSERT_EQUAL_UINT16(kMaxEpochs, r.epochs);  // ran to the limit
      stuck++;
    }
  }
  TEST_ASSERT_TRUE(stuck > 0);
}

void test_stuck_start_restarts_and_passes() {
  Board b{Config()};
  PostResult pr = SelfTest(b).run();
  Trainer t(b);
  t.begin(pr);
  TEST_ASSERT_TRUE(t.calibrate());
  t.randomizeWeights(1);  // seeds the fresh starts
  t.setTaps(kStuckTaps);
  size_t from = b.lines().size();
  TrainResult r = t.run(kMaxEpochs, 1);
  int restartLines = 0;
  for (size_t i = from; i < b.lines().size(); i++)
    if (b.lines()[i].rfind("TRAIN,restart,", 0) == 0) {
      restartLines++;
      printf("    %s\n", b.lines()[i].c_str());
    }
  printf("  stuck start, restarts on: %s after %u epochs, %u restart(s)\n", r.passed ? "PASS" : "FAIL",
         r.epochs, r.restarts);
  TEST_ASSERT_TRUE(r.passed);
  TEST_ASSERT_TRUE(r.restarts >= 1);
  TEST_ASSERT_EQUAL_INT(r.restarts, restartLines);
  TEST_ASSERT_TRUE(r.epochs <= kReasonableEpochs);
  TEST_ASSERT_TRUE(b.truePrediction(false, false) < 0.132);
  TEST_ASSERT_TRUE(b.truePrediction(true, false) > 0.163);
  TEST_ASSERT_TRUE(b.truePrediction(false, true) > 0.163);
  TEST_ASSERT_TRUE(b.truePrediction(true, true) < 0.132);
}

// A stalled run of another function starts again on that function: this AND
// start gets stuck, restarts and ends as AND.
void test_restart_keeps_the_function() {
  const uint16_t kStuckAnd[16] = {250, 158, 99, 9, 165, 160, 82, 156, 81, 14, 125, 254, 180, 142, 194, 155};
  int restarted = 0;
  for (uint32_t seed = 1; seed <= 5; seed++) {
    Config c;
    c.seed = seed;
    Board b(c);
    PostResult pr = SelfTest(b).run();
    Trainer t(b);
    t.begin(pr);
    TEST_ASSERT_TRUE(t.calibrate());
    t.setFunction(3);  // AND: both switches at 1
    t.randomizeWeights(1);
    t.setTaps(kStuckAnd);
    TrainResult r = t.run(kMaxEpochs, 0);
    printf("  AND from a stuck start, noise seed %u: %s after %u epochs, %u restart(s)\n", seed,
           r.passed ? "PASS" : "FAIL", r.epochs, r.restarts);
    TEST_ASSERT_TRUE(r.passed);
    if (r.restarts) restarted++;
    TEST_ASSERT_TRUE(b.truePrediction(false, false) < 0.132);
    TEST_ASSERT_TRUE(b.truePrediction(true, false) < 0.132);
    TEST_ASSERT_TRUE(b.truePrediction(false, true) < 0.132);
    TEST_ASSERT_TRUE(b.truePrediction(true, true) > 0.163);
  }
  TEST_ASSERT_TRUE(restarted > 0);
}

// A run that never improves restarts every kStallEpochs, kMaxRestarts
// times and no more, each time from fresh weights in the middle of the
// range, and still ends on the best weights it measured.
void test_restart_limit() {
  Board b{Config()};
  PostResult pr = SelfTest(b).run();
  Trainer t(b);
  t.begin(pr);
  TEST_ASSERT_TRUE(t.calibrate());
  t.learningRate = 0;  // never improves
  t.setTaps(kStuckTaps);
  size_t from = b.lines().size();
  TrainResult r = t.run(1000, 1);
  TEST_ASSERT_FALSE(r.passed);
  TEST_ASSERT_EQUAL_UINT16(1000, r.epochs);
  TEST_ASSERT_EQUAL_UINT8(train::kMaxRestarts, r.restarts);
  uint32_t lastAt = 0;
  int n = 0;
  for (size_t i = from; i < b.lines().size(); i++) {
    unsigned at, k;
    if (sscanf(b.lines()[i].c_str(), "TRAIN,restart,%u,%u", &at, &k) != 2) continue;
    n++;
    TEST_ASSERT_EQUAL_UINT(n, k);
    TEST_ASSERT_TRUE(at - lastAt >= train::kStallEpochs);
    TEST_ASSERT_TRUE(at - lastAt <= train::kStallEpochs + 1);
    lastAt = at;
  }
  TEST_ASSERT_EQUAL_INT(train::kMaxRestarts, n);
  // The weights left on the pots come from one of the tries: the stuck
  // start, or a fresh start in the middle fifth of the conductance range
  // (one tap of rounding either way).
  Network net = boardNet();
  float gLo = tapToConductance(net, 0), gHi = tapToConductance(net, net.maxTap);
  uint16_t now[16];
  t.taps(now);
  bool same = true, mid = true;
  for (int k = 0; k < 16; k++) {
    if (now[k] != kStuckTaps[k]) same = false;
    float f0 = (tapToConductance(net, now[k] > 0 ? now[k] - 1 : 0) - gLo) / (gHi - gLo);
    float f1 = (tapToConductance(net, now[k] < net.maxTap ? now[k] + 1 : now[k]) - gLo) / (gHi - gLo);
    if (f1 < train::kInitLow || f0 > train::kInitLow + train::kInitSpan) mid = false;
  }
  TEST_ASSERT_TRUE(same || mid);
}

// Once every case is right, training goes on until the smallest margin is
// at least 30 mV two epochs in a row (the first right epochs were thinner).
void test_trains_on_for_margin() {
  int thinStarts = 0;
  for (uint32_t s = 1; s <= 6; s++) {
    MarginRun m = runForMargin(train::kGoodMarginMv, s);
    TEST_ASSERT_TRUE(m.res.passed);
    TEST_ASSERT_TRUE(m.firstRight > 0);
    size_t n = m.marginMv.size();
    TEST_ASSERT_TRUE(n >= 2);
    TEST_ASSERT_TRUE(m.marginMv[n - 1] >= train::kGoodMarginMv - 0.05);
    TEST_ASSERT_TRUE(m.marginMv[n - 2] >= train::kGoodMarginMv - 0.05);
    TEST_ASSERT_TRUE(m.res.last.marginUv >= train::kGoodMarginMv * 1000);
    if (m.marginMv[m.firstRight - 1] < train::kGoodMarginMv) thinStarts++;
    // No epoch before the pass had two good margins in a row. The log
    // prints each output cut to 0.1 mV, so a margin read from it can be up
    // to 0.1 mV more than the trainer's own: allow for that.
    const double clear = train::kGoodMarginMv + 0.1;
    for (size_t i = 1; i + 1 < n; i++)
      TEST_ASSERT_FALSE(m.marginMv[i] >= clear && m.marginMv[i - 1] >= clear);
  }
  TEST_ASSERT_TRUE(thinStarts > 0);  // the case this feature is for happened
}

// A margin the board can never reach: after kPolishEpochs more epochs
// the first right epoch passes anyway.
void test_margin_cap() {
  MarginRun m = runForMargin(1000, 1);
  TEST_ASSERT_TRUE(m.res.passed);
  TEST_ASSERT_TRUE(m.res.epochs >= m.firstRight + train::kPolishEpochs);
  TEST_ASSERT_TRUE(m.res.epochs <= m.firstRight + train::kPolishEpochs + 10);
  TEST_ASSERT_TRUE(m.res.last.correct);
  TEST_ASSERT_EQUAL_UINT8(0, m.res.restarts);
}

// The pump correction follows the self-test's measured pump strength.
void test_pump_correction() {
  Config c;
  c.pumpGain = 0.5;
  Board b(c);
  PostResult pr = SelfTest(b).run();
  Trainer t(b);
  t.begin(pr);
  // Nominal 500 codes per uA; a half-strength pump needs about twice that.
  TEST_ASSERT_INT_WITHIN(250, 1000, t.calibration().codesPerUa[0]);
  TEST_ASSERT_INT_WITHIN(250, 1000, t.calibration().codesPerUa[1]);
}

// Train, save to EEPROM, then "power-cycle": a fresh board with the same
// parts and the same EEPROM bytes restores the weights and still does XOR.
void test_saved_weights_survive_power_cycle() {
  Config c;
  Board b(c);
  PostResult pr = SelfTest(b).run();
  Network net = boardNet();
  Trainer t(b);
  t.begin(pr);
  TEST_ASSERT_TRUE(t.calibrate());
  t.randomizeWeights(7);
  TEST_ASSERT_TRUE(t.run(kMaxEpochs, 0).passed);
  uint16_t taps[kMaxNetWeights];
  t.taps(taps);
  WeightStore(b, net).save(taps, t.calibration(), t.function());

  c.seed = 99;  // different noise after the power cycle
  Board b2(c);
  WeightStore st2(b2, net);
  for (uint16_t a = 0; a < st2.size(); a++) b2.eepromWrite(a, b.eepromRead(a));
  PostResult pr2 = SelfTest(b2).run();
  Trainer t2(b2);
  t2.begin(pr2);
  uint16_t got[kMaxNetWeights];
  Calibration cal = t2.calibration();
  uint8_t f = 0xEE;
  TEST_ASSERT_EQUAL_UINT8(store::kOk, st2.load(got, cal, f));
  TEST_ASSERT_EQUAL_UINT8(0, f);
  TEST_ASSERT_EQUAL_UINT16_ARRAY(taps, got, net.nWeights);
  t2.setCalibration(cal);
  t2.setTaps(got);
  EpochResult r;
  TEST_ASSERT_TRUE(t2.evaluate(r));
  TEST_ASSERT_TRUE(r.correct);
  TEST_ASSERT_TRUE(b2.truePrediction(false, false) < 0.132);
  TEST_ASSERT_TRUE(b2.truePrediction(true, false) > 0.163);
  TEST_ASSERT_TRUE(b2.truePrediction(false, true) > 0.163);
  TEST_ASSERT_TRUE(b2.truePrediction(true, true) < 0.132);
}

// Many starting weights on the nominal board: none may get stuck.
void test_many_starts() {
  uint32_t worst = 0, sum = 0;
  const uint32_t n = 40;
  for (uint32_t s = 1; s <= n; s++) {
    Config c;
    c.seed = s;
    Board b(c);
    PostResult pr = SelfTest(b).run();
    Trainer t(b);
    t.begin(pr);
    TEST_ASSERT_TRUE(t.calibrate());
    t.randomizeWeights(s * 7919u);
    TrainResult r = t.run(kMaxEpochs, 0);
    TEST_ASSERT_TRUE(r.passed);
    sum += r.epochs;
    if (r.epochs > worst) worst = r.epochs;
  }
  printf("  %u starts: mean %u epochs, worst %u\n", n, sum / n, worst);
  TEST_ASSERT_TRUE(worst <= kReasonableEpochs);
}

// The same for the functions the switches pick besides XOR (1 OR, 2 NAND,
// 3 AND), checked against the comparator thresholds.
void test_many_starts_of_the_other_functions() {
  const uint8_t kAnswers[4] = {0b0110, 0b1110, 0b0111, 0b1000};  // bit x: answer for inputs x (X1 = bit 0)
  for (uint8_t f = 1; f < 4; f++) {
    uint32_t worst = 0, sum = 0;
    const uint32_t n = 20;
    for (uint32_t s = 1; s <= n; s++) {
      Config c;
      c.seed = s;
      Board b(c);
      PostResult pr = SelfTest(b).run();
      Trainer t(b);
      t.begin(pr);
      TEST_ASSERT_TRUE(t.calibrate());
      t.setFunction(f);
      t.randomizeWeights(s * 7919u);
      TrainResult r = t.run(kMaxEpochs, 0);
      TEST_ASSERT_TRUE(r.passed);
      for (uint8_t x = 0; x < 4; x++) {
        double v = b.truePrediction(x & 1, x & 2);
        TEST_ASSERT_TRUE((kAnswers[f] >> x) & 1 ? v > 0.163 + kTrueMarginV : v < 0.132 - kTrueMarginV);
      }
      sum += r.epochs;
      if (r.epochs > worst) worst = r.epochs;
    }
    printf("  %s, %u starts: mean %u epochs, worst %u\n", kFunctionName[f], n, sum / n, worst);
    TEST_ASSERT_TRUE(worst <= kReasonableEpochs);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_weight_resistance_matches_datasheet);
  RUN_TEST(test_calibration_tracks_board);
  RUN_TEST(test_pump_correction);
  RUN_TEST(test_nominal);
  RUN_TEST(test_other_starting_weights);
  RUN_TEST(test_pots_low_and_high);
  RUN_TEST(test_diodes);
  RUN_TEST(test_rail_and_references);
  RUN_TEST(test_pump_strength);
  RUN_TEST(test_noisy_adc);
  RUN_TEST(test_low_noise_adc);
  RUN_TEST(test_buffer_offsets);
  RUN_TEST(test_slow_settling);
  RUN_TEST(test_saved_weights_survive_power_cycle);
  RUN_TEST(test_many_starts);
  RUN_TEST(test_many_starts_of_the_other_functions);
  RUN_TEST(test_stuck_start_fails_without_restart);
  RUN_TEST(test_stuck_start_restarts_and_passes);
  RUN_TEST(test_restart_keeps_the_function);
  RUN_TEST(test_restart_limit);
  RUN_TEST(test_trains_on_for_margin);
  RUN_TEST(test_margin_cap);
  return UNITY_END();
}
