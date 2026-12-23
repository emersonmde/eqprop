#include "self_test.h"

#include <math.h>

#include "board_map.h"
#include "report.h"

namespace eqprop {

using namespace post;

namespace {
constexpr ads1115::Pga kPga = ads1115::kFsr4096;
constexpr ads1115::Rate kRate = ads1115::kSps128;

// Hard checks on direction have no real upper limit; a swing this large
// can't happen on a 5 V board.
constexpr int32_t kNoUpperUv = 5000000;

int32_t absDiff(int32_t a, int32_t b) { return a > b ? a - b : b - a; }

uint16_t clampCode(int32_t c) {
  if (c < 0) return 0;
  if (c > mcp4822::kMaxCode) return mcp4822::kMaxCode;
  return static_cast<uint16_t>(c);
}
}  // namespace

// ---------------- reporting ----------------

void SelfTest::fail(uint8_t test) {
  r_.failMask |= static_cast<uint8_t>(1u << (test - 1));
  if (r_.firstFail == 0 || test < r_.firstFail) r_.firstFail = test;
}

void SelfTest::printCheck(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
                          uint8_t decimals, FlashStr unit, FlashStr status) {
  Line l;
  l.str(EQ_FS("POST,")).u32(test).chr(',').str(name).chr(',');
  l.fixed(value, decimals).chr(',').fixed(lo, decimals).chr(',').fixed(hi, decimals);
  l.chr(',').str(unit).chr(',').str(status);
  hal_.println(l.c_str());
}

bool SelfTest::check(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
                     uint8_t decimals, FlashStr unit) {
  bool ok = value >= lo && value <= hi;
  if (!ok) fail(test);
  printCheck(test, name, value, lo, hi, decimals, unit, ok ? EQ_FS("PASS") : EQ_FS("FAIL"));
  return ok;
}

bool SelfTest::checkSoft(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
                         uint8_t decimals, FlashStr unit) {
  bool ok = value >= lo && value <= hi;
  if (!ok) {
    r_.warnMask |= static_cast<uint8_t>(1u << (test - 1));
    if (r_.warnCount < 255) r_.warnCount++;
  }
  printCheck(test, name, value, lo, hi, decimals, unit, ok ? EQ_FS("PASS") : EQ_FS("WARN"));
  return ok;
}

void SelfTest::info(uint8_t test, const char* name, int32_t value, uint8_t decimals,
                    FlashStr unit) {
  Line l;
  l.str(EQ_FS("POST,")).u32(test).chr(',').str(name).chr(',').fixed(value, decimals);
  l.str(EQ_FS(",,,")).str(unit).str(EQ_FS(",INFO"));
  hal_.println(l.c_str());
}

void SelfTest::skip(uint8_t test, const char* name) {
  r_.skipMask |= static_cast<uint8_t>(1u << (test - 1));
  Line l;
  l.str(EQ_FS("POST,")).u32(test).chr(',').str(name).str(EQ_FS(",,,,,SKIP"));
  hal_.println(l.c_str());
}

// Same checks with the name in flash.
bool SelfTest::check(uint8_t test, FlashStr name, int32_t value, int32_t lo, int32_t hi,
                     uint8_t decimals, FlashStr unit) {
  Line n;
  n.str(name);
  return check(test, n.c_str(), value, lo, hi, decimals, unit);
}
bool SelfTest::checkSoft(uint8_t test, FlashStr name, int32_t value, int32_t lo, int32_t hi,
                         uint8_t decimals, FlashStr unit) {
  Line n;
  n.str(name);
  return checkSoft(test, n.c_str(), value, lo, hi, decimals, unit);
}
void SelfTest::info(uint8_t test, FlashStr name, int32_t value, uint8_t decimals, FlashStr unit) {
  Line n;
  n.str(name);
  info(test, n.c_str(), value, decimals, unit);
}
void SelfTest::skip(uint8_t test, FlashStr name) {
  Line n;
  n.str(name);
  skip(test, n.c_str());
}

// ---------------- helpers ----------------

bool SelfTest::readNodes(int32_t uv[4]) {
  hal_.delayMs(kSettleMs);
  static const ads1115::Mux kMux[4] = {ads1115::kAin0, ads1115::kAin1, ads1115::kAin2,
                                       ads1115::kAin3};
  for (uint8_t n = 0; n < kNumNodes; n++) {
    if (!adc_.readMicrovolts(kMux[n], kPga, kRate, kAverage, uv[n])) return false;
  }
  return true;
}

// Every weight to tap 0 (about 102.5k) except the listed ones (1-based
// weight numbers), which go to tap 256 (about 2.57k).
void SelfTest::setWeights(const uint8_t* fullTapWeights, uint8_t count) {
  uint16_t taps[kNumWeights];
  for (uint8_t k = 0; k < kNumWeights; k++) taps[k] = 0;
  for (uint8_t i = 0; i < count; i++) taps[fullTapWeights[i] - 1] = mcp4251::kMaxTap;
  Network net = loadP(&kBoardNetwork);
  pots_.writeWeights(net, taps);
}

// ---------------- 1 rail ----------------

bool SelfTest::testRail() {
  uint16_t code = hal_.readBandgap();
  r_.railMv = code ? static_cast<int32_t>((1100UL * 1023UL + code / 2) / code) : 0;
  return check(kRail, EQ_FS("rail_bandgap"), r_.railMv, kRailMinMv, kRailMaxMv, 3, EQ_FS("V"));
}

// ---------------- 2 adc ----------------

bool SelfTest::testAdc() {
  uint16_t lo = 0, hi = 0;
  bool ack = adc_.readRegister(ads1115::kRegLoThresh, lo);
  if (!check(kAdc, EQ_FS("adc_ack_0x48"), ack ? 1 : 0, 1, 1, 0, EQ_FS("bool"))) {
    skip(kAdc, EQ_FS("adc_registers"));
    skip(kAdc, EQ_FS("adc_convert"));
    return false;
  }
  bool ok = true;
  adc_.readRegister(ads1115::kRegHiThresh, hi);  // a failed read leaves 0 and fails below
  ok &= check(kAdc, EQ_FS("adc_lo_thresh"), lo, ads1115::kLoThreshReset, ads1115::kLoThreshReset, 0,
              EQ_FS("reg"));
  ok &= check(kAdc, EQ_FS("adc_hi_thresh"), hi, ads1115::kHiThreshReset, ads1115::kHiThreshReset, 0,
              EQ_FS("reg"));
  int16_t code = 0;
  bool conv = adc_.convert(ads1115::kAin0, kPga, kRate, code);
  ok &= check(kAdc, EQ_FS("adc_convert"), conv ? 1 : 0, 1, 1, 0, EQ_FS("bool"));
  return ok;
}

// ---------------- 3 pots ----------------

bool SelfTest::testPots() {
  static const uint16_t kValues[] = {0, 1, 128, 255, 256};
  constexpr uint8_t kN = sizeof(kValues) / sizeof(kValues[0]);
  bool ok = true;
  for (uint8_t p = 0; p < kNumPots; p++) {
    for (uint8_t w = 0; w < 2; w++) {
      uint8_t good = 0;
      for (uint8_t i = 0; i < kN; i++) {
        uint16_t got = 0xFFFF;
        bool v1 = pots_.write(p, w, kValues[i]);
        bool v2 = pots_.read(p, w, got);
        if (v1 && v2 && got == kValues[i]) {
          good++;
        } else {
          Line name;
          name.str(FlashStr{kPotName[p]}).str(w ? EQ_FS("_P1") : EQ_FS("_P0")).str(EQ_FS("_wrote_")).u32(kValues[i]);
          // Report what came back; 511 usually means no chip answered.
          check(kPots, name.c_str(), got, kValues[i], kValues[i], 0, EQ_FS("tap"));
        }
      }
      Line name;
      name.str(FlashStr{kPotName[p]}).str(w ? EQ_FS("_P1") : EQ_FS("_P0")).str(EQ_FS("_readback"));
      ok &= check(kPots, name.c_str(), good, kN, kN, 0, EQ_FS("of5"));
    }
  }
  // Give every wiper a different value, then read all back. Catches two
  // chips answering to one chip select, and writes landing on the wrong
  // wiper.
  uint8_t good = 0;
  for (uint8_t p = 0; p < kNumPots; p++) {
    for (uint8_t w = 0; w < 2; w++) pots_.write(p, w, static_cast<uint16_t>(10 + 20 * p + 7 * w));
  }
  for (uint8_t p = 0; p < kNumPots; p++) {
    for (uint8_t w = 0; w < 2; w++) {
      uint16_t got = 0;
      pots_.read(p, w, got);
      if (got == static_cast<uint16_t>(10 + 20 * p + 7 * w)) good++;
    }
  }
  ok &= check(kPots, EQ_FS("pots_distinct"), good, 16, 16, 0, EQ_FS("of16"));
  return ok;
}

// ---------------- 4 inputs ----------------

bool SelfTest::testInputs() {
  bool ok = true;
  for (uint8_t combo = 0; combo < 4; combo++) {
    bool x1 = combo & 2, x2 = combo & 1;
    hal_.driveInputs(x1, x2);
    hal_.delayMs(5);
    for (uint8_t which = 0; which < 2; which++) {
      bool high = which ? x2 : x1;
      int16_t expect = high ? kInputHighCode : kInputLowCode;
      int32_t got = hal_.readInputSense(which);
      Line name;
      name.str(which ? EQ_FS("X2") : EQ_FS("X1")).str(EQ_FS("_when_")).u32(x1).u32(x2);
      ok &= check(kInputs, name.c_str(), got, expect - kInputTolCodes, expect + kInputTolCodes, 0,
                  EQ_FS("code"));
    }
  }
  hal_.driveInputs(false, false);
  return ok;
}

// ---------------- 5 pumps ----------------

bool SelfTest::testPumps() {
  bool ok = true;
  pots_.writeAll(0);
  hal_.driveInputs(false, false);
  uint16_t z = clampCode(r_.railMv / 2);
  dac_.write(kDacYP, z);
  dac_.write(kDacYN, z);
  r_.dacZero[0] = r_.dacZero[1] = z;
  for (uint8_t ch = 0; ch < 2; ch++) {
    uint8_t own = ch == kDacYP ? kYP : kYN;
    int32_t up[4], dn[4];
    dac_.write(ch, clampCode(static_cast<int32_t>(z) + kPumpStepCodes));
    bool okUp = readNodes(up);
    dac_.write(ch, clampCode(static_cast<int32_t>(z) - kPumpStepCodes));
    bool okDn = readNodes(dn);
    dac_.write(ch, z);
    if (!okUp || !okDn) {
      check(kPumps, EQ_FS("pump_adc_read"), 0, 1, 1, 0, EQ_FS("bool"));
      return false;
    }
    int32_t dOwn = up[own] - dn[own];
    int32_t dOther = 0;
    for (uint8_t n = 0; n < kNumNodes; n++) {
      if (n != own && absDiff(up[n], dn[n]) > dOther) dOther = absDiff(up[n], dn[n]);
    }
    // Hard: the pump moves its own node up when the DAC goes up.
    // Check names: pumpYP_moves_YP, pumpYP_step_size, ... (YN for ch 1).
    FlashStr out{kNodeName[own]};
    Line n;
    n.str(EQ_FS("pump")).str(out).str(EQ_FS("_moves_")).str(out);
    bool okOwn = check(kPumps, n.c_str(), dOwn, kPumpOwnHardMinUv, kNoUpperUv, 3, EQ_FS("mV"));
    ok &= okOwn;
    if (okOwn) r_.pumpSwingUv[ch] = dOwn;
    // Soft: by about the amount the model predicts, and mostly only its own node.
    n.clear();
    n.str(EQ_FS("pump")).str(out).str(EQ_FS("_step_size"));
    checkSoft(kPumps, n.c_str(), dOwn, kPumpOwnMinUv, kPumpOwnMaxUv, 3, EQ_FS("mV"));
    n.clear();
    n.str(EQ_FS("pump")).str(out).str(EQ_FS("_moves_others"));
    checkSoft(kPumps, n.c_str(), dOther, 0, kPumpOtherMaxUv, 3, EQ_FS("mV"));
    // Zero-current code: with every weight equal, the output node sits at
    // the mean of H1 and H2 when no current flows. Fit a line through the
    // two points and find where the offset crosses zero.
    int32_t offUp = up[own] - (up[kH1] + up[kH2]) / 2;
    int32_t offDn = dn[own] - (dn[kH1] + dn[kH2]) / 2;
    int32_t slope = offUp - offDn;  // per 2 * kPumpStepCodes
    int32_t zero = 0;
    if (okOwn && slope > 0) {
      // Float, not 64-bit integers: the 64-bit divide costs about 1 KB of flash.
      int32_t shift = static_cast<int32_t>(static_cast<float>(offUp) * (2 * kPumpStepCodes) / slope);
      zero = static_cast<int32_t>(z) + kPumpStepCodes - shift;
    }
    n.clear();
    n.str(EQ_FS("pump")).str(out).str(EQ_FS("_zero_code"));
    checkSoft(kPumps, n.c_str(), zero, kPumpZeroMin, kPumpZeroMax, 0, EQ_FS("code"));
    if (zero >= kPumpZeroHardMin && zero <= kPumpZeroHardMax) {
      r_.dacZero[ch] = clampCode(zero);
      r_.dacZeroMeasured[ch] = true;
    } else {
      n.clear();
      n.str(EQ_FS("pump")).str(out).str(EQ_FS("_zero_kept"));
      info(kPumps, n.c_str(), z, 0, EQ_FS("code"));  // fit implausible: keep rail / 2
    }
  }
  dac_.write(kDacYP, r_.dacZero[0]);
  dac_.write(kDacYN, r_.dacZero[1]);
  return ok;
}

// ---------------- 6 nodes ----------------

// Weight states (1-based weight numbers at tap 256, the rest at tap 0).
static const uint8_t kLow[] = {9, 10};
static const uint8_t kHigh[] = {11, 12};
static const uint8_t kSplit[] = {9, 12, 13, 16};
static const uint8_t kEqual[] = {13, 14, 15, 16};

bool SelfTest::testNodes() {
  int32_t lo[4], hi[4], sp[4];
  hal_.driveInputs(false, false);
  dac_.write(kDacYP, r_.dacZero[0]);
  dac_.write(kDacYN, r_.dacZero[1]);
  setWeights(kLow, 2);
  bool ok = readNodes(lo);
  setWeights(kHigh, 2);
  ok = ok && readNodes(hi);
  setWeights(kSplit, 4);
  ok = ok && readNodes(sp);
  if (!ok) {
    check(kNodes, EQ_FS("node_adc_read"), 0, 1, 1, 0, EQ_FS("bool"));
    return false;
  }
  ok = true;
  int32_t center[4];
  int32_t cMin = 0, cMax = 0, cSum = 0;
  for (uint8_t n = 0; n < kNumNodes; n++) {
    Line name;
    name.str(FlashStr{kNodeName[n]}).str(EQ_FS("_follows_bias"));
    // Hard: moving the bias from V_LOW to V_HIGH raises every node.
    ok &= check(kNodes, name.c_str(), hi[n] - lo[n], kSpreadHardMinUv, kNoUpperUv, 3, EQ_FS("mV"));
    name.clear();
    name.str(FlashStr{kNodeName[n]}).str(EQ_FS("_high_minus_low"));
    checkSoft(kNodes, name.c_str(), hi[n] - lo[n], kSpreadMinUv, kSpreadMaxUv, 3, EQ_FS("mV"));
    center[n] = (hi[n] + lo[n]) / 2;
    if (n == 0 || center[n] < cMin) cMin = center[n];
    if (n == 0 || center[n] > cMax) cMax = center[n];
    cSum += center[n];
  }
  checkSoft(kNodes, EQ_FS("node_centers_spread"), cMax - cMin, 0, kCenterSpreadMaxUv, 3, EQ_FS("mV"));
  // Split: H1 and YP pulled down, H2 and YN pulled up. A swapped ADC
  // channel, swapped chip select or open weight shows up here.
  static const int8_t kDir[4] = {-1, +1, -1, +1};
  for (uint8_t n = 0; n < kNumNodes; n++) {
    Line name;
    name.str(FlashStr{kNodeName[n]}).str(kDir[n] < 0 ? EQ_FS("_split_goes_down") : EQ_FS("_split_goes_up"));
    int32_t moved = (sp[n] - center[n]) * kDir[n];
    // Hard: the right direction. Soft: the right amount.
    ok &= check(kNodes, name.c_str(), moved, kSplitHardMinUv, kNoUpperUv, 3, EQ_FS("mV"));
    name.clear();
    name.str(FlashStr{kNodeName[n]}).str(EQ_FS("_split_size"));
    checkSoft(kNodes, name.c_str(), moved, kSplitMinUv, kSpreadMaxUv, 3, EQ_FS("mV"));
  }
  // The centers sit at V_MID (rail / 2), so they give a second, more
  // accurate rail estimate than the bandgap.
  r_.railFromNodesMv = (cSum / kNumNodes) * 2 / 1000;
  info(kNodes, EQ_FS("rail_from_nodes"), r_.railFromNodesMv, 3, EQ_FS("V"));
  return ok;
}

// ---------------- 7 adc noise and offset ----------------

bool SelfTest::testAdcNoise() {
  static const uint8_t* const kStates[4] = {kEqual, kLow, kHigh, kSplit};
  static const uint8_t kCounts[4] = {4, 2, 2, 4};
  constexpr int32_t n = kNoiseReads;
  hal_.driveInputs(false, false);
  dac_.write(kDacYP, r_.dacZero[0]);
  dac_.write(kDacYN, r_.dacZero[1]);
  // Sum over positions of n * sum(d^2) - sum(d)^2, d = code - first code:
  // n * (n - 1) times each position's variance, in steps squared.
  int32_t spread = 0;
  int32_t outSum[2] = {0, 0};  // YP, YN in the "equal" state: n * mean code
  for (uint8_t s = 0; s < 4; s++) {
    setWeights(kStates[s], kCounts[s]);
    hal_.delayMs(kSettleMs);
    for (uint8_t node = 0; node < kNumNodes; node++) {
      int16_t first = 0;
      int16_t sum = 0;
      uint16_t sumSq = 0;
      for (uint8_t i = 0; i < n; i++) {
        int16_t code;
        if (!adc_.convert(static_cast<ads1115::Mux>(ads1115::kAin0 + node), kPga,
                          ads1115::kSps860, code)) {
          check(kAdcNoise, EQ_FS("noise_adc_read"), 0, 1, 1, 0, EQ_FS("bool"));
          return false;
        }
        if (i == 0) first = code;
        // Spread around the first reading; clamped so that a node still
        // moving (or wild noise) can't overflow the sums. 32 x 40^2 fits.
        int16_t d = code - first;
        if (d > 40) d = 40;
        if (d < -40) d = -40;
        sum += d;
        sumSq += static_cast<uint16_t>(d * d);
      }
      spread += static_cast<int32_t>(sumSq) * n - static_cast<int32_t>(sum) * sum;
      if (s == 0 && node >= kYP) outSum[node - kYP] = static_cast<int32_t>(first) * n + sum;
    }
  }
  // Pooled variance in uV^2 (one step = 125 uV), less the rounding to
  // whole steps (uniform: 1/12 step squared).
  float var = spread * (15625.0f / (4 * kNumNodes * n * (n - 1))) - 15625.0f / 12;
  r_.adcNoiseUv = var > 0 ? static_cast<int32_t>(sqrtf(var) + 0.5f) : 0;
  r_.ypYnOffsetUv = (outSum[0] - outSum[1]) * 125 / n;
  // Soft: too little noise to dither the steps (no upper limit here).
  checkSoft(kAdcNoise, EQ_FS("adc_noise"), r_.adcNoiseUv, kNoiseMinUv, kNoUpperUv, 3, EQ_FS("mV"));
  info(kAdcNoise, EQ_FS("adc_offset_yp_minus_yn"), r_.ypYnOffsetUv, 3, EQ_FS("mV"));
  return true;
}

// ---------------- run ----------------

PostResult SelfTest::run() {
  r_ = PostResult();
  {
    Line l;
    l.str(EQ_FS("POST,0,start,,,,,INFO"));
    hal_.println(l.c_str());
  }
  testRail();
  // The DAC powers up shut down, which makes both pumps pull about 5 uA
  // out of YP and YN. Set both to an estimated zero right away.
  {
    uint16_t z = clampCode(r_.railMv ? r_.railMv / 2 : 2500);
    dac_.write(kDacYP, z);
    dac_.write(kDacYN, z);
  }
  bool adcOk = testAdc();
  bool potsOk = testPots();
  testInputs();
  if (adcOk && potsOk) {
    testPumps();
    testNodes();
    testAdcNoise();
  } else {
    skip(kPumps, EQ_FS("pumps_need_adc_and_pots"));
    skip(kNodes, EQ_FS("nodes_need_adc_and_pots"));
    skip(kAdcNoise, EQ_FS("noise_needs_adc_and_pots"));
  }
  // Leave the board in a neutral state: pots at power-on mid-scale,
  // pumps at zero current, switches back in control of the inputs.
  pots_.writeAll(128);
  uint16_t z0 = r_.dacZero[0] ? r_.dacZero[0] : clampCode(r_.railMv / 2);
  uint16_t z1 = r_.dacZero[1] ? r_.dacZero[1] : clampCode(r_.railMv / 2);
  dac_.write(kDacYP, z0);
  dac_.write(kDacYN, z1);
  hal_.releaseInputs();

  // Result: FAIL blocks training; WARN means the board works but differs
  // from the model (count of WARN lines in the value field); PASS is clean.
  Line l;
  if (r_.firstFail) {
    l.str(EQ_FS("POST,0,result,")).u32(r_.firstFail).str(EQ_FS(",0,0,first_failed_test,FAIL"));
  } else if (r_.warnCount) {
    l.str(EQ_FS("POST,0,result,")).u32(r_.warnCount).str(EQ_FS(",0,0,warnings,WARN"));
  } else {
    l.str(EQ_FS("POST,0,result,0,0,0,code,PASS"));
  }
  hal_.println(l.c_str());
  return r_;
}

}  // namespace eqprop
