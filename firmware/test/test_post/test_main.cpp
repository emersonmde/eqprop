// The power-on self-test against a simulated board: it must pass across
// part tolerances and catch each injected fault in the right test.
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include <cmath>
#include <string>

#include "board_map.h"
#include "self_test.h"
#include "sim_board.h"

using namespace eqprop;
using sim::Board;
using sim::Config;

void setUp() {}
void tearDown() {}

namespace {
const bool kVerbose = getenv("POST_VERBOSE") != nullptr;

PostResult runPost(Board& b) {
  SelfTest t(b);
  PostResult r = t.run();
  if (kVerbose || !r.passed()) {
    for (const auto& l : b.lines()) printf("    %s\n", l.c_str());
  }
  return r;
}

void expectPass(const Config& c) {
  Board b(c);
  PostResult r = runPost(b);
  TEST_ASSERT_EQUAL_UINT8(0, r.firstFail);
  TEST_ASSERT_EQUAL_UINT8(0, r.failMask);
  TEST_ASSERT_EQUAL_UINT8(0, r.skipMask);
  TEST_ASSERT_EQUAL_UINT8(0, r.warnCount);
  TEST_ASSERT_TRUE(r.clean());
}

// Passes with no warnings, except that test 7 may warn: at the model's
// 0.3 step of ADC noise its estimate reads low for a few seeds in 1000 on
// the nominal board (it depends on where each reading sits between two
// steps). Boards that must be clean run expectPass at 0.5 step.
void expectPassBarNoiseWarn(const Config& c) {
  Board b(c);
  PostResult r = runPost(b);
  TEST_ASSERT_TRUE(r.passed());
  TEST_ASSERT_EQUAL_UINT8(0, r.failMask);
  TEST_ASSERT_EQUAL_UINT8(0, r.skipMask);
  TEST_ASSERT_BITS(~(1u << (post::kAdcNoise - 1)) & 0xFF, 0, r.warnMask);
}

// Passes (LED steady on) but reports WARN lines from the given test.
PostResult expectPassWithWarnings(const Config& c, uint8_t warnTest, Board** keep = nullptr) {
  static Board* last = nullptr;
  delete last;
  last = new Board(c);
  SelfTest t(*last);
  PostResult r = t.run();
  if (kVerbose || !r.passed())
    for (const auto& l : last->lines()) printf("    %s\n", l.c_str());
  TEST_ASSERT_EQUAL_UINT8(0, r.firstFail);
  TEST_ASSERT_TRUE(r.passed());
  TEST_ASSERT_FALSE(r.clean());
  TEST_ASSERT_TRUE(r.warnCount > 0);
  TEST_ASSERT_BITS(1u << (warnTest - 1), 1u << (warnTest - 1), r.warnMask);
  char want[48];
  snprintf(want, sizeof want, "POST,0,result,%u,0,0,warnings,WARN", r.warnCount);
  TEST_ASSERT_EQUAL_STRING(want, last->lines().back().c_str());
  if (keep) *keep = last;
  return r;
}

PostResult expectFail(const Config& c, uint8_t firstFail) {
  Board b(c);
  SelfTest t(b);
  PostResult r = t.run();
  if (kVerbose || r.firstFail != firstFail)
    for (const auto& l : b.lines()) printf("    %s\n", l.c_str());
  TEST_ASSERT_EQUAL_UINT8(firstFail, r.firstFail);
  return r;
}

bool hasLine(const Board& b, const char* text) {
  for (const auto& l : b.lines())
    if (l.find(text) != std::string::npos) return true;
  return false;
}
}  // namespace

// ---------- passes on good boards ----------

void test_nominal_board_passes() {
  expectPassBarNoiseWarn(Config());
  Config c;
  c.adcNoiseLsb = 0.5;
  expectPass(c);
}

// Every pot at the same extreme makes the nodes sit at the same few
// voltages, so test 7's noise estimate (which depends on where each
// reading sits between two ADC steps) can read low at the model's 0.3
// step of noise: two of these corners get a test 7 WARN for about 4 seeds
// in 10. So the corners run clean at 0.5 step, and at 0.3 step they may
// warn from test 7 only. Boards with mixed tolerances warn at 0.3 step
// about 1 time in 500 (README, "ADC noise and the YP - YN offset").
void test_tolerance_corners_pass() {
  const double rabs[] = {80e3, 120e3};
  const double iss[] = {3e-8, 3e-7};
  const double rails[] = {4.75, 5.1};
  for (double rab : rabs)
    for (double is : iss)
      for (double rail : rails) {
        Config c;
        for (double& r : c.rab) r = rab;
        c.diodeIs = is;
        c.rail = rail;
        c.adcNoiseLsb = 0.5;
        expectPass(c);
        c.adcNoiseLsb = 0.3;
        Board b(c);
        PostResult r = runPost(b);
        TEST_ASSERT_TRUE(r.passed());
        TEST_ASSERT_EQUAL_UINT8(0, r.failMask);
        TEST_ASSERT_EQUAL_UINT8(0, r.skipMask);
        TEST_ASSERT_BITS(~(1u << (post::kAdcNoise - 1)) & 0xFF, 0, r.warnMask);
      }
}

void test_mixed_pots_and_reference_errors_pass() {
  Config c;
  const double rab[8] = {80e3, 120e3, 95e3, 110e3, 85e3, 118e3, 82e3, 119e3};
  for (int i = 0; i < 8; i++) c.rab[i] = rab[i];
  c.vLowErr = 0.01;
  c.vHighErr = -0.01;
  c.vMidH1Err = 0.01;
  c.vMidH2Err = -0.01;
  c.vMidPumpErr = 0.01;
  c.dacGain = 1.02;
  c.bandgap = 1.0;  // ATmega bandgap low end
  c.adcNoiseLsb = 2.0;
  expectPass(c);
  c.bandgap = 1.2;
  c.dacGain = 0.98;
  expectPass(c);
}

void test_switch_positions_do_not_matter() {
  Config c;
  c.switchX1 = true;
  c.switchX2 = true;
  expectPassBarNoiseWarn(c);
}

// ---------- leaves the board in its safe resting state ----------

void test_post_leaves_safe_state() {
  Board b{Config()};
  PostResult r = runPost(b);
  TEST_ASSERT_TRUE(r.passed());
  for (int p = 0; p < kNumPots; p++)
    for (int w = 0; w < 2; w++) TEST_ASSERT_EQUAL_UINT16(128, b.wiper(p, w));
  TEST_ASSERT_FALSE(b.inputsDriven());
  for (int ch = 0; ch < 2; ch++) {
    TEST_ASSERT_TRUE(b.dacActive(ch));
    // Within 15 codes (30 nA) of the true zero-current code.
    int zero = static_cast<int>(std::lround(b.trueZeroCode()));
    TEST_ASSERT_INT_WITHIN(15, zero, b.dacCode(ch));
    TEST_ASSERT_INT_WITHIN(15, zero, r.dacZero[ch]);
  }
  TEST_ASSERT_INT32_WITHIN(25, 5000, r.railFromNodesMv);
}

void test_report_is_csv() {
  Config c;
  c.adcNoiseLsb = 0.5;  // a clean pass on every seed (see expectPassBarNoiseWarn)
  Board b{c};
  runPost(b);
  TEST_ASSERT_TRUE(b.lines().size() > 40);
  TEST_ASSERT_EQUAL_STRING("POST,0,start,,,,,INFO", b.lines().front().c_str());
  TEST_ASSERT_EQUAL_STRING("POST,0,result,0,0,0,code,PASS", b.lines().back().c_str());
  for (const auto& l : b.lines()) {
    int commas = 0;
    for (char ch : l) commas += ch == ',';
    TEST_ASSERT_EQUAL_INT_MESSAGE(7, commas, l.c_str());
    TEST_ASSERT_TRUE(l.size() < 96);
  }
}

// ---------- catches faults in the right test ----------

void test_missing_adc_fails_test_2_and_skips_5_6() {
  Config c;
  c.missingAdc = true;
  PostResult r = expectFail(c, post::kAdc);
  TEST_ASSERT_BITS(0x70, 0x70, r.skipMask);  // tests 5, 6 and 7 skipped
}

// I2C timeout path: an ADC that answers but never finishes a conversion,
// or that stops answering (stuck bus: every call waits out the driver's
// 3 ms timeout), fails test 2 within a few seconds instead of hanging.
void test_adc_stuck_busy_fails_test_2_without_hanging() {
  Config c;
  c.adcStuckBusy = true;
  Board b(c);
  PostResult r = SelfTest(b).run();
  TEST_ASSERT_EQUAL_UINT8(post::kAdc, r.firstFail);
  TEST_ASSERT_TRUE(b.millis() < 10000);
}

void test_adc_bus_timeouts_fail_test_2_without_hanging() {
  Config c;
  c.adcLostAtMs = 1;  // gone before the self-test reaches it
  Board b(c);
  PostResult r = SelfTest(b).run();
  TEST_ASSERT_EQUAL_UINT8(post::kAdc, r.firstFail);
  TEST_ASSERT_BITS(0x70, 0x70, r.skipMask);
  TEST_ASSERT_TRUE(b.millis() < 10000);
}

void test_missing_pot_fails_test_3() {
  for (int p = 0; p < kNumPots; p++) {
    Config c;
    c.missingPot = p;
    PostResult r = expectFail(c, post::kPots);
    TEST_ASSERT_BITS(0x70, 0x70, r.skipMask);
  }
}

void test_stuck_pot_fails_test_3() {
  Config c;
  c.stuckPot = 5;
  expectFail(c, post::kPots);
}

void test_shorted_chip_selects_fail_test_3() {
  Config c;
  c.csShortA = 2;
  c.csShortB = 3;
  Board b(c);
  SelfTest t(b);
  PostResult r = t.run();
  TEST_ASSERT_EQUAL_UINT8(post::kPots, r.firstFail);
  TEST_ASSERT_TRUE(hasLine(b, "pots_distinct"));
}

void test_stuck_mux_fails_test_4() {
  Config c;
  c.muxStuckLow = true;
  expectFail(c, post::kInputs);
}

void test_dead_dac_fails_test_5() {
  Config c;
  c.missingDac = true;
  expectFail(c, post::kPumps);
}

void test_dead_pump_fails_test_5() {
  Config c;
  c.deadPumpYP = true;
  expectFail(c, post::kPumps);
}

// Swapped ADC channels and open weights make nodes move the wrong way:
// a hard fault, not a warning.
void test_swapped_adc_channels_fail() {
  Config c;
  c.swapAdcH1H2 = true;
  PostResult r = expectFail(c, post::kNodes);
  TEST_ASSERT_BITS(0x20, 0x20, r.failMask);
}

void test_open_output_weight_fails_test_6() {
  Config c;
  c.openWeight = 12;  // W13, H1 -> YP
  PostResult r = expectFail(c, post::kNodes);
  (void)r;
}

void test_open_input_weight_fails_test_6() {
  Config c;
  c.openWeight = 8;  // W9, V_LOW -> H1
  expectFail(c, post::kNodes);
}

void test_low_rail_fails_test_1() {
  Config c;
  c.rail = 4.0;
  Board b(c);
  SelfTest t(b);
  PostResult r = t.run();
  TEST_ASSERT_EQUAL_UINT8(post::kRail, r.firstFail);
}

// ---------- a v1 board that differs from the model still passes ----------

void test_strong_pumps_warn_but_pass() {
  Config c;
  c.pumpGain = 3.0;  // Howland resistors off: 3x the designed current
  PostResult r = expectPassWithWarnings(c, post::kPumps);
  // The measured swing is recorded so training can scale its nudge.
  TEST_ASSERT_INT32_WITHIN(20000, 177000, r.pumpSwingUv[0]);
}

void test_weak_pumps_warn_but_pass() {
  Config c;
  c.pumpGain = 0.3;
  PostResult r = expectPassWithWarnings(c, post::kPumps);
  TEST_ASSERT_INT32_WITHIN(5000, 17700, r.pumpSwingUv[1]);
}

void test_leaky_diodes_warn_but_pass() {
  Config c;
  c.diodeIs = 3e-6;  // 10x leakier than the worst the model allows
  expectPassWithWarnings(c, post::kNodes);
}

// Stiffer diodes swing the nodes wider, as a board near 0 C does (the
// realistic simulation saw up to 665 mV): about 661 mV passes clean, and
// only past 700 mV does test 6 warn.
void test_wide_node_swing_limit_is_700_mv() {
  Config cold;
  cold.diodeIs = 1e-8;
  cold.diodeNVt = 1.2 * 0.02585;
  Board* b = nullptr;
  {
    // No test 6 warning. Test 7 may warn: these diodes put the nodes where
    // the noise estimate reads low for about 7 seeds in 100.
    Board bc(cold);
    PostResult r = runPost(bc);
    TEST_ASSERT_TRUE(r.passed());
    TEST_ASSERT_EQUAL_UINT8(0, r.failMask);
    TEST_ASSERT_BITS(~(1u << (post::kAdcNoise - 1)) & 0xFF, 0, r.warnMask);
  }
  Config colder = cold;
  colder.diodeIs = 5e-9;  // about 703 mV
  expectPassWithWarnings(colder, post::kNodes, &b);
  TEST_ASSERT_TRUE(hasLine(*b, "_high_minus_low,"));
  TEST_ASSERT_TRUE(hasLine(*b, ",330.000,700.000,mV,WARN"));
}

void test_offset_pump_zero_is_measured_and_used() {
  Config c;
  c.vMidPumpErr = 0.15;  // V_MID_PUMP 15% high: zero code ~2875, outside 2200..2800
  Board* b = nullptr;
  PostResult r = expectPassWithWarnings(c, post::kPumps, &b);
  for (int ch = 0; ch < 2; ch++) {
    TEST_ASSERT_TRUE(r.dacZeroMeasured[ch]);
    int zero = static_cast<int>(std::lround(b->trueZeroCode()));
    TEST_ASSERT_INT_WITHIN(15, zero, r.dacZero[ch]);
    TEST_ASSERT_INT_WITHIN(15, zero, b->dacCode(ch));  // left at the measured zero
  }
}

void test_clean_board_records_pump_values() {
  Board b{Config()};
  PostResult r = runPost(b);
  // Passes with no warnings but (for about 1 seed in 500) test 7's.
  TEST_ASSERT_TRUE(r.passed());
  TEST_ASSERT_EQUAL_UINT8(0, r.failMask);
  TEST_ASSERT_BITS(~(1u << (post::kAdcNoise - 1)) & 0xFF, 0, r.warnMask);
  for (int ch = 0; ch < 2; ch++) {
    TEST_ASSERT_TRUE(r.dacZeroMeasured[ch]);
    TEST_ASSERT_INT32_WITHIN(15000, 59000, r.pumpSwingUv[ch]);
  }
  // Test 7 on a board with 0.3 step (37.5 uV) noise and no offsets: over
  // 2000 seeds the estimate ran from 22 to 44 uV (median 34).
  TEST_ASSERT_INT32_WITHIN(15, 35, r.adcNoiseUv);
  TEST_ASSERT_INT32_WITHIN(60, 0, r.ypYnOffsetUv);
  TEST_ASSERT_TRUE(hasLine(b, "POST,7,adc_noise,"));
  TEST_ASSERT_TRUE(hasLine(b, "POST,7,adc_offset_yp_minus_yn,"));
}

// Training dithers sub-step nudges with the ADC's own noise. Too little
// noise is a WARN on test 7; the self-test still passes (LED steady).
void test_low_noise_adc_warns_but_passes() {
  // 0.15 step or less warns on every seed (2000 of 2000); 0.2 step on
  // about 99 seeds in 100, so it is not tested here.
  for (double lsb : {0.0, 0.1, 0.15}) {
    Config c;
    c.adcNoiseLsb = lsb;
    Board* b = nullptr;
    PostResult r = expectPassWithWarnings(c, post::kAdcNoise, &b);
    TEST_ASSERT_EQUAL_UINT8(1u << (post::kAdcNoise - 1), r.warnMask);  // only test 7
    TEST_ASSERT_TRUE(r.adcNoiseUv < post::kNoiseMinUv);
    bool found = false;
    for (const auto& l : b->lines())
      if (l.rfind("POST,7,adc_noise,", 0) == 0) found = l.find(",WARN") != std::string::npos;
    TEST_ASSERT_TRUE(found);
  }
}

// More noise than the model is fine for this check (no upper limit).
void test_noisy_adc_passes_test_7() {
  Config c;
  c.adcNoiseLsb = 2.0;
  Board b(c);
  PostResult r = runPost(b);
  TEST_ASSERT_TRUE(r.passed());
  TEST_ASSERT_BITS(1u << (post::kAdcNoise - 1), 0, r.warnMask);
  TEST_ASSERT_INT32_WITHIN(40, 250, r.adcNoiseUv);
}

// U17 buffer offsets show in the measured YP - YN; the H1 and H2 buffer
// offsets don't. The datasheet's worst case is 1.6 mV per buffer. The
// match is within a few percent, not exact: test 5 finds each pump's zero
// through the same buffers, so an offset leaves a small real current that
// moves the outputs a little (the comparator sees that move too).
void test_buffer_offsets_are_measured() {
  const double kOff[3][4] = {{0, 0, 1.6e-3, -1.6e-3}, {1e-3, -1e-3, -0.7e-3, 0.4e-3},
                             {0, 0, 10e-3, 0}};
  for (const auto& off : kOff) {
    Config c;
    for (int i = 0; i < 4; i++) c.bufferOffset[i] = off[i];
    Board b(c);
    PostResult r = runPost(b);
    TEST_ASSERT_TRUE(r.passed());
    int32_t want = static_cast<int32_t>(std::lround((off[2] - off[3]) * 1e6));
    printf("  buffer offsets %.1f %.1f %.1f %.1f mV: measured YP - YN %d uV (true %d)\n", off[0] * 1e3,
           off[1] * 1e3, off[2] * 1e3, off[3] * 1e3, r.ypYnOffsetUv, want);
    TEST_ASSERT_INT32_WITHIN(80 + std::abs(want) * 4 / 100, want, r.ypYnOffsetUv);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_nominal_board_passes);
  RUN_TEST(test_tolerance_corners_pass);
  RUN_TEST(test_mixed_pots_and_reference_errors_pass);
  RUN_TEST(test_switch_positions_do_not_matter);
  RUN_TEST(test_post_leaves_safe_state);
  RUN_TEST(test_report_is_csv);
  RUN_TEST(test_strong_pumps_warn_but_pass);
  RUN_TEST(test_weak_pumps_warn_but_pass);
  RUN_TEST(test_leaky_diodes_warn_but_pass);
  RUN_TEST(test_wide_node_swing_limit_is_700_mv);
  RUN_TEST(test_offset_pump_zero_is_measured_and_used);
  RUN_TEST(test_clean_board_records_pump_values);
  RUN_TEST(test_low_noise_adc_warns_but_passes);
  RUN_TEST(test_noisy_adc_passes_test_7);
  RUN_TEST(test_buffer_offsets_are_measured);
  RUN_TEST(test_missing_adc_fails_test_2_and_skips_5_6);
  RUN_TEST(test_adc_stuck_busy_fails_test_2_without_hanging);
  RUN_TEST(test_adc_bus_timeouts_fail_test_2_without_hanging);
  RUN_TEST(test_missing_pot_fails_test_3);
  RUN_TEST(test_stuck_pot_fails_test_3);
  RUN_TEST(test_shorted_chip_selects_fail_test_3);
  RUN_TEST(test_stuck_mux_fails_test_4);
  RUN_TEST(test_dead_dac_fails_test_5);
  RUN_TEST(test_dead_pump_fails_test_5);
  RUN_TEST(test_swapped_adc_channels_fail);
  RUN_TEST(test_open_output_weight_fails_test_6);
  RUN_TEST(test_open_input_weight_fails_test_6);
  RUN_TEST(test_low_rail_fails_test_1);
  return UNITY_END();
}
