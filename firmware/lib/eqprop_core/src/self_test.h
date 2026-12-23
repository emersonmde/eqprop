// Power-on self-test (POST).
//
// Runs once at boot, takes about 3 to 4 seconds, and reports each check on
// serial as one CSV line:
//
//   POST,<test>,<check>,<value>,<min>,<max>,<unit>,<PASS|WARN|FAIL|SKIP|INFO>
//
// Two kinds of check. A hard check finds a fault that makes training
// impossible or unsafe (a chip that doesn't answer, a pot that doesn't
// hold its value, a node that moves the wrong way); it prints FAIL and
// blocks training. A soft check compares a measurement with the circuit
// model; this is a v1 board and the parts may not match the model, so
// it prints WARN and the self-test still passes. Training adapts to the
// measured values instead.
//
// Tests, in order. The L LED shows only pass (steady) or fail (fast
// flashing); which test failed is on serial.
//   1 rail     +5V rail from the ATmega's internal 1.1 V bandgap
//   2 adc      ADS1115 answers at 0x48, registers at reset values, converts
//   3 pots     every wiper of U6..U13 reads back what was written,
//              and each chip select reaches only its own chip
//   4 inputs   the Nano can set X1/X2 through the muxes (read on A0/A1)
//   5 pumps    each DAC channel moves its own output node, the right way,
//              by the right amount; finds each pump's zero-current code
//   6 nodes    H1, H2, YP, YN land where the circuit model says for three
//              known weight settings (catches swapped or open weights,
//              swapped ADC channels, dead diodes or references)
//   7 adcnoise ADC noise at the trainer's sample rate, and the offset
//              between the YP and YN channels with the network at a state
//              where both outputs sit at the same voltage
//
// Tests 5 to 7 need tests 2 and 3; if either failed they are skipped.
//
// Hard: rail range, ADC answers and converts, every pot reads back and
// each chip select reaches only its chip, inputs follow the Nano, each
// pump moves its own node the right way by at least a few mV, and in
// test 6 every node moves the right way.
// Soft: pump step size, crosstalk and zero code; node swing sizes and
// centers in test 6; ADC noise too low to dither the 125 uV steps in
// test 7. The YP - YN offset in test 7 is INFO only.
//
// Limits come from a Monte Carlo run of the repo's circuit model
// (sim/eqprop) with pot end-to-end resistance +-20%, diode saturation
// current x0.3..x3, references +-1% and rails 4.75..5.1 V, with margin.
#pragma once
#include <stdint.h>

#include "drivers.h"
#include "hal.h"

namespace eqprop {

namespace post {
enum Test : uint8_t {
  kRail = 1, kAdc = 2, kPots = 3, kInputs = 4, kPumps = 5, kNodes = 6, kAdcNoise = 7
};
constexpr uint8_t kNumTests = 7;

// 1 rail. The bandgap is 1.0..1.2 V, so this is a coarse check only.
constexpr int32_t kRailMinMv = 4300;
constexpr int32_t kRailMaxMv = 5600;

// 4 inputs: X = V_LOW is 0.1990 of the rail (code 204 of 1023),
// V_HIGH is 0.8010 (code 819).
constexpr int16_t kInputLowCode = 204;
constexpr int16_t kInputHighCode = 819;
constexpr int16_t kInputTolCodes = 35;

// ADC sampling for tests 5 and 6.
constexpr uint8_t kAverage = 8;
constexpr uint16_t kSettleMs = 30;

// 5 pumps: step each DAC channel +-250 codes (+-0.5 uA) around zero with
// all weights at tap 0. Model: own node moves 47..67 mV, others < 10 mV.
// The upper limit allows for one open output weight (about 2x).
constexpr uint16_t kPumpStepCodes = 250;
// Hard: the own node must move up by at least this much (a dead DAC or
// pump moves it by ~0).
constexpr int32_t kPumpOwnHardMinUv = 8000;
// Soft limits (WARN):
constexpr int32_t kPumpOwnMinUv = 30000;
constexpr int32_t kPumpOwnMaxUv = 140000;
constexpr int32_t kPumpOtherMaxUv = 25000;
// Zero-current code = V_MID_PUMP in mV (rail / 2), allowing DAC gain error.
constexpr int32_t kPumpZeroMin = 2200;
constexpr int32_t kPumpZeroMax = 2800;
// A zero code outside the soft limits is still used inside these; outside
// them the self-test keeps rail / 2 and warns.
constexpr int32_t kPumpZeroHardMin = 1500;
constexpr int32_t kPumpZeroHardMax = 3500;

// 6 nodes. "low": W9 = W10 = 256, others 0. "high": W11 = W12 = 256.
// "split": W9 = W12 = W13 = W16 = 256. Inputs 00, pumps at zero current.
// Model: high - low = 416..549 mV per node; split moves each node
// 196..274 mV from its center, H1/YP down and H2/YN up. The realistic
// simulation (sim-realistic) adds about 2.7 mV per degree C colder: up to
// 623 mV at room temperature and 665 mV at 0 C, so the top limit
// (also the split's) is 700 mV.
constexpr int32_t kSpreadMinUv = 330000;
constexpr int32_t kSpreadMaxUv = 700000;
constexpr int32_t kCenterSpreadMaxUv = 80000;
constexpr int32_t kSplitMinUv = 120000;
// Hard: every node must move the right way by at least these amounts
// (catches swapped ADC channels, swapped chip selects, open weights).
constexpr int32_t kSpreadHardMinUv = 60000;
constexpr int32_t kSplitHardMinUv = 30000;

// 7 adcnoise. Training measures nudges far smaller than one 125 uV ADC
// step and relies on the ADC's own noise to dither them (averaged reads
// then land between steps). Reads kNoiseReads single conversions per
// channel at 860 SPS, the trainer's rate, in four weight states (the three
// from test 6 and "equal" below), so 16 channel-state positions.
// Each position's spread is a mix of noise and rounding to whole steps;
// pooling the 16 and taking off the rounding part (1/12 step squared)
// estimates the noise. The estimate reads low below about 0.3 step, so
// treat it as a flag, not a precise figure. WARN below 25 uV: on the
// simulated board that flags noise of 0.2 step or less every time,
// 0.25 step (a quarter) about half the time, and 0.3 step never. The
// ADS1115 datasheet gives about 0.3 step at this rate.
constexpr uint8_t kNoiseReads = 32;
constexpr int32_t kNoiseMinUv = 25;
// "equal": W13..W16 = 256, others 0, inputs 00, pumps at zero current.
// Both outputs then sit within a few uV of each other on every simulated
// board (Monte Carlo, 200 boards: rms 2 uV, worst 5 uV), so the measured
// YP - YN is the channels' own offset: mostly the U17 buffer offsets.
}  // namespace post

struct PostResult {
  uint8_t firstFail = 0;  // 0 = all passed, else the first failing test
  uint8_t failMask = 0;   // bit (n-1) set if test n failed
  uint8_t skipMask = 0;   // bit (n-1) set if test n was skipped
  uint8_t warnMask = 0;   // bit (n-1) set if test n had a soft check outside the model
  uint8_t warnCount = 0;  // number of WARN lines
  int32_t railMv = 0;     // from the bandgap
  int32_t railFromNodesMv = 0;  // 2 x mean node center (test 6), 0 if unknown
  // Zero-current DAC codes for the YP and YN pumps, measured in test 5
  // (rail / 2 estimate if test 5 didn't run or the fit was implausible).
  uint16_t dacZero[2] = {0, 0};
  bool dacZeroMeasured[2] = {false, false};
  // Own-node swing for a +-250 code pump step, in uV (0 if not measured);
  // lets training scale its nudge to this board's real pump strength.
  int32_t pumpSwingUv[2] = {0, 0};
  // Test 7: ADC noise estimate in uV (0 if not measured), and the
  // measured YP - YN offset in uV at the "equal" state. The trainer does
  // not subtract the offset: it comes mostly from the U17 buffers, which
  // also feed the prediction comparator, so the LEDs see the same offset
  // the trainer does (see README, "ADC offset and noise").
  int32_t adcNoiseUv = 0;
  int32_t ypYnOffsetUv = 0;
  bool passed() const { return firstFail == 0; }  // warnings still pass
  bool clean() const { return firstFail == 0 && warnCount == 0; }
};

class SelfTest {
 public:
  explicit SelfTest(Hal& hal) : hal_(hal), pots_(hal), dac_(hal), adc_(hal) {}
  PostResult run();

 private:
  bool testRail();
  bool testAdc();
  bool testPots();
  bool testInputs();
  bool testPumps();
  bool testNodes();
  bool testAdcNoise();
  bool readNodes(int32_t uv[4]);
  void setWeights(const uint8_t* fullTapWeights, uint8_t count);

  // Report one hard check; returns whether it passed and records failures.
  bool check(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
             uint8_t decimals, FlashStr unit);
  bool check(uint8_t test, FlashStr name, int32_t value, int32_t lo, int32_t hi,
             uint8_t decimals, FlashStr unit);
  // Report one soft check: outside the limits prints WARN, never FAIL.
  bool checkSoft(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
                 uint8_t decimals, FlashStr unit);
  bool checkSoft(uint8_t test, FlashStr name, int32_t value, int32_t lo, int32_t hi,
                 uint8_t decimals, FlashStr unit);
  void printCheck(uint8_t test, const char* name, int32_t value, int32_t lo, int32_t hi,
                  uint8_t decimals, FlashStr unit, FlashStr status);
  void info(uint8_t test, const char* name, int32_t value, uint8_t decimals, FlashStr unit);
  void info(uint8_t test, FlashStr name, int32_t value, uint8_t decimals, FlashStr unit);
  void skip(uint8_t test, const char* name);
  void skip(uint8_t test, FlashStr name);
  void fail(uint8_t test);

  Hal& hal_;
  Pots pots_;
  Dac dac_;
  Adc adc_;
  PostResult r_;
};

}  // namespace eqprop
