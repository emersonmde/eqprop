// Calibration and the EqProp training core, driven by a Network table
// (network.h) rather than XOR-specific code.
//
// One epoch, for each sample of the dataset:
//   1. drive the inputs, pumps at zero current, wait the settling time
//   2. free phase: read the prediction (signed sum of the pump nodes)
//   3. nudged phases: push +I and -I (I = nudge current, sign from the
//      error) into the pump nodes and read every node each time
//   4. add (dV+^2 - dV-^2) / (4 b) for each weight, b = I / |error|
// then step every weight's conductance against the summed gradient
// (G -= lr * grad, kept as a float so small steps add up between taps)
// and write the nearest tap. This is the symmetric-nudge rule from
// sim/eqprop/training.py with a fixed nudge current, which the
// simulation showed copes with the ADS1115's 125 uV steps.
#pragma once
#include <stdint.h>

#include "board_map.h"
#include "drivers.h"
#include "hal.h"
#include "network.h"
#include "report.h"
#include "self_test.h"

namespace eqprop {

// Measured at the start of training; everything training needs to know
// about this particular board.
struct Calibration {
  uint16_t settleMs = 5;     // wait after any change before reading
  uint8_t navg = 4;          // ADC readings averaged per node
  uint16_t nudgeNa = 1000;   // nudge current magnitude, nA
  uint16_t noiseUv = 0;      // worst node noise, rms
  uint16_t dacZero[kMaxPumps] = {2500, 2500};  // zero-current DAC codes
  uint16_t codesPerUa[kMaxPumps] = {500, 500};  // DAC codes per uA, corrected
  int32_t railUv = 5000000;  // +5V rail, sets V_LOW / V_HIGH
};

namespace train {
// Conductance step per unit gradient. The repo's sim uses 5e-9 with a
// loss target; for "classify all four cases" 4e-8 was 8x faster in the
// simulated board with no runs lost (2e-8 and 8e-8 lost 1-3%).
constexpr float kLearningRate = 4e-8f;
constexpr float kInitLow = 0.4f;   // starting weights: this fraction of the
constexpr float kInitSpan = 0.2f;  // conductance range, plus up to this much
constexpr uint8_t kNoiseReads = 32;
constexpr uint16_t kQuietMs = 300;          // wait before taking reference values
constexpr uint16_t kSettleTimeoutMs = 500;
constexpr uint16_t kSettleMinMs = 2;
constexpr uint16_t kSettleMaxMs = 250;
constexpr uint32_t kTargetSigmaUv = 30;     // per averaged reading, if kNavgMax allows
constexpr uint8_t kNavgMin = 4;
constexpr uint8_t kNavgMax = 16;            // more bought nothing in the simulation but time
constexpr uint16_t kNudgeNa = 1000;
constexpr uint16_t kBigNudgeNa = 2000;      // when noise stays high at kNavgMax
constexpr int16_t kPassMarginMv = 20;       // beyond the comparator thresholds: "right"
constexpr uint8_t kPassStreak = 2;          // epochs in a row
// Once every case is right, train on until the smallest margin is at least
// kGoodMarginMv, kPassStreak epochs in a row. After kPolishEpochs more
// epochs, a right epoch passes anyway (README, "Training on for margin").
constexpr int16_t kGoodMarginMv = 30;
constexpr uint16_t kPolishEpochs = 100;
// Stall: this many epochs in a row without the loss beating its best (this
// try) by kStallGain. Then the trainer starts again from fresh mid-range
// weights, up to kMaxRestarts times (README, "Restart when stuck").
constexpr uint16_t kStallEpochs = 150;
constexpr float kStallGain = 0.01f;
constexpr uint8_t kMaxRestarts = 3;
}  // namespace train

struct EpochResult {
  float loss = 0;                       // 0.5 * sum(error^2), V^2
  int32_t predUv[kMaxSamples] = {0};    // measured free-phase predictions
  bool correct = false;                 // every sample past the thresholds with margin
  int32_t marginUv = 0;                 // smallest distance past its threshold (negative: wrong side)
  uint8_t okMask = 0;                   // bit i: sample i past its threshold with margin
  bool ok = true;                       // false if the ADC stopped answering
  bool stopped = false;                 // hooks asked to stop mid-epoch
};

// Called by the trainer between completed free/nudged measurements.
class TrainHooks {
 public:
  // Before sample i is driven (expectHigh: its target is a 1).
  virtual void onSample(uint8_t i, bool expectHigh) = 0;
  // Polled before each sample; true stops training there.
  virtual bool stopRequested() = 0;
};

struct TrainResult {
  bool passed = false;
  bool stopped = false;   // stopRequested() ended it
  bool bestCorrect = false;  // the kept weights classified every case
  uint16_t epochs = 0;       // all tries together
  uint8_t restarts = 0;      // fresh starts after a stall
  EpochResult last;
};

// Board-independent pieces, in trainer.cpp.
namespace train {
uint16_t clampCode(int32_t c);
uint32_t xorshift(uint32_t& s);
// CAL,<name><suffix>,<value>,<unit>
void calLine(Hal& hal, FlashStr name, FlashStr suffix, uint32_t value, FlashStr unit);
// Training log, one line per epoch (README, "Training log"):
// EPOCH,<epoch>,<loss V^2>,<settle ms>,<averaging>,<nudge nA>,
//       then per sample <prediction mV>,<1 if right with margin else 0>
void logEpoch(Hal& hal, uint16_t epoch, const EpochResult& r, uint8_t nSamples,
              const Calibration& cal);
// Once per run, before the first EPOCH line:
// CASES,<class high mV>,<class low mV>,<margin mV>,
//       then per sample <input bits, input 1 first>:<target mV>
void logCases(Hal& hal, const Network& net);
}  // namespace train

// The trainer for one board type B (network.h). Everything about the
// network's shape is a compile-time constant here; the tables are read
// from flash. Use Trainer (below) for the board this firmware is built for.
template <class B>
class TrainerFor {
 public:
  // The network, as compile-time constants.
  static constexpr uint8_t kInputs = B::net().nInputs;
  static constexpr uint8_t kSources = B::net().nSources;
  static constexpr uint8_t kNodes = B::net().nNodes;
  static constexpr uint8_t kWeights = B::net().nWeights;
  static constexpr uint8_t kPumps = B::net().nPumps;
  static constexpr uint8_t kSamples = B::net().nSamples;
  static constexpr uint8_t kFunctions = B::net().nFunctions;
  static_assert(kSources <= kMaxSources && kNodes <= kMaxNodes && kWeights <= kMaxNetWeights &&
                    kPumps <= kMaxPumps && kSamples <= kMaxSamples,
                "network larger than the limits in network.h");

  explicit TrainerFor(Hal& hal);

  // Take the rail, pump zero codes and pump strengths from the self-test.
  void begin(const PostResult& post);
  // Measure noise and settling time; pick averaging and nudge size.
  // Prints CAL lines. Returns false if the ADC stopped answering.
  bool calibrate();
  const Calibration& calibration() const { return cal_; }
  void setCalibration(const Calibration& c) { cal_ = c; }

  // Which function to train and check against (network.h; 0 at power-on).
  void setFunction(uint8_t f) { function_ = f; }
  uint8_t function() const { return kFunctions > 1 ? function_ : 0; }

  // Weights: random in the middle of the range (seeded), or given taps.
  // A restart after a stall continues the same random sequence.
  void randomizeWeights(uint32_t seed);
  void setTaps(const uint16_t* taps);
  uint16_t tap(uint8_t k) const;
  void taps(uint16_t* out) const;

  bool epoch(EpochResult& r);
  // Train until every case is right with kGoodMarginMv kPassStreak epochs
  // in a row (or right at all after kPolishEpochs more), the hooks ask to
  // stop, or maxEpochs run out (all tries together). A stalled try that
  // isn't right starts again from fresh weights, up to maxRestarts times.
  // The pots are then left at the weights the passing epoch measured, or
  // else those of the best measured epoch of any try (right first, then
  // lowest loss), not the last update.
  // logEvery = 0 prints nothing, else one EPOCH line every logEvery epochs
  // (and the last one) and a TRAIN,restart line at each restart.
  TrainResult run(uint16_t maxEpochs, uint16_t logEvery);

  // Measure predictions without training (inference check).
  bool evaluate(EpochResult& r);

  // Pumps to zero current and inputs back to the switches.
  void rest();

  float learningRate = train::kLearningRate;
  uint8_t maxRestarts = train::kMaxRestarts;
  int16_t goodMarginMv = train::kGoodMarginMv;
  TrainHooks* hooks = nullptr;

 private:
  static constexpr Network net() { return B::net(); }
  static float conductance(uint16_t tap) {
    return tapToConductance(net().rSeries, net().rWiper, net().rPotNominal, net().maxTap, tap);
  }

  void applyInputs(uint8_t bits);
  void setPumps(float amps);  // sign * amps into each pump node
  bool readNode(uint8_t n, uint8_t navg, int32_t& uv);
  bool readAll(int32_t* uv);
  bool predictUv(int32_t& uv);
  float sourceVolts(uint8_t s, uint8_t bits) const;
  float terminalVolts(uint8_t t, uint8_t bits, const int32_t* nodeUv) const;
  bool measureNoise(uint16_t& worstUv);
  Sample sample(uint8_t i) const { return loadP(&net().samples[function() * kSamples + i]); }
  bool freePhase(uint8_t i, const Sample& s, float& err, EpochResult& r);
  bool settleTime(uint8_t which, uint16_t bandUv, uint16_t& ms);
  void writeTaps();
  static bool expectHigh(const Sample& s);

  Hal& hal_;
  Pots pots_;
  Dac dac_;
  Adc adc_;
  Calibration cal_;
  float g_[kWeights];
  float gMin_, gMax_;
  uint8_t function_ = 0;
  uint32_t rng_ = 0;  // where the next fresh start draws from
};

// The trainer for the board this firmware is built for (board_map.h).
using Trainer = TrainerFor<TargetBoard>;

}  // namespace eqprop

#include "trainer_impl.h"
