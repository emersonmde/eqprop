// Template definitions for TrainerFor<B> (trainer.h). Included from
// trainer.h only.
#pragma once
#include <math.h>

// Keep a large function out of its caller: each has one caller, and merged
// into Controller::train the compiler spends about 460 bytes more flash.
#define EQ_NOINLINE __attribute__((noinline))

namespace eqprop {

// Out-of-line definitions of the compile-time constants (C++11 needs these
// if one is ever bound to a reference).
template <class B> constexpr uint8_t TrainerFor<B>::kInputs;
template <class B> constexpr uint8_t TrainerFor<B>::kSources;
template <class B> constexpr uint8_t TrainerFor<B>::kNodes;
template <class B> constexpr uint8_t TrainerFor<B>::kWeights;
template <class B> constexpr uint8_t TrainerFor<B>::kPumps;
template <class B> constexpr uint8_t TrainerFor<B>::kSamples;
template <class B> constexpr uint8_t TrainerFor<B>::kFunctions;

namespace train {
constexpr ads1115::Pga kPga = ads1115::kFsr4096;
constexpr ads1115::Rate kRate = ads1115::kSps860;
}  // namespace train

template <class B>
TrainerFor<B>::TrainerFor(Hal& hal) : hal_(hal), pots_(hal), dac_(hal), adc_(hal) {
  gMin_ = conductance(0);
  gMax_ = conductance(net().maxTap);
  for (uint8_t k = 0; k < kWeights; k++) g_[k] = conductance(net().maxTap / 2);
}

template <class B>
void TrainerFor<B>::begin(const PostResult& post) {
  int32_t railMv = post.railFromNodesMv ? post.railFromNodesMv : post.railMv;
  if (railMv > 0) cal_.railUv = railMv * 1000;
  for (uint8_t p = 0; p < kPumps && p < kMaxPumps; p++) {
    Pump pump = loadP(&net().pumps[p]);
    uint8_t ch = pump.dac;
    if (post.dacZero[ch]) cal_.dacZero[p] = post.dacZero[ch];
    // Nominal codes per uA from the pump's transconductance, corrected by
    // how strongly this board's pump moved its node in the self-test.
    float nominal = 1e-6f / net().ampsPerCode;
    float strength = 1.0f;
    if (post.pumpSwingUv[ch] > 0 && net().modelPumpSwingUv > 0) {
      strength = static_cast<float>(post.pumpSwingUv[ch]) / static_cast<float>(net().modelPumpSwingUv);
      if (strength < 0.25f) strength = 0.25f;
      if (strength > 4.0f) strength = 4.0f;
    }
    cal_.codesPerUa[p] = static_cast<uint16_t>(nominal / strength + 0.5f);
  }
}

// ---------------- hardware helpers ----------------

template <class B>
void TrainerFor<B>::applyInputs(uint8_t bits) {
  // Specific to this board: two digital inputs through the muxes.
  hal_.driveInputs(bits & 1, bits & 2);
}

template <class B>
void TrainerFor<B>::setPumps(float amps) {
  for (uint8_t p = 0; p < kPumps; p++) {
    Pump pump = loadP(&net().pumps[p]);
    float codes = amps * pump.sign * 1e6f * cal_.codesPerUa[p];
    dac_.write(pump.dac, train::clampCode(static_cast<int32_t>(cal_.dacZero[p]) + lroundf(codes)));
  }
}

template <class B>
bool TrainerFor<B>::readNode(uint8_t n, uint8_t navg, int32_t& uv) {
  NetNode node = loadP(&net().nodes[n]);
  return adc_.readMicrovolts(static_cast<ads1115::Mux>(node.adcMux), train::kPga, train::kRate, navg, uv);
}

template <class B>
bool TrainerFor<B>::readAll(int32_t* uv) {
  for (uint8_t n = 0; n < kNodes; n++) {
    if (!readNode(n, cal_.navg, uv[n])) return false;
  }
  return true;
}

template <class B>
bool TrainerFor<B>::predictUv(int32_t& uv) {
  uv = 0;
  for (uint8_t p = 0; p < kPumps; p++) {
    Pump pump = loadP(&net().pumps[p]);
    int32_t v;
    if (!readNode(pump.node, cal_.navg, v)) return false;
    uv += pump.sign * v;
  }
  return true;
}

template <class B>
float TrainerFor<B>::sourceVolts(uint8_t s, uint8_t bits) const {
  Source src = loadP(&net().sources[s]);
  bool high = src.input < 0 ? src.fixedHigh : (((bits >> src.input) & 1) != src.invert);
  return (high ? net().highRatio : net().lowRatio) * (cal_.railUv * 1e-6f);
}

template <class B>
float TrainerFor<B>::terminalVolts(uint8_t t, uint8_t bits, const int32_t* nodeUv) const {
  if (t < kSources) return sourceVolts(t, bits);
  return nodeUv[t - kSources] * 1e-6f;
}

// ---------------- calibration ----------------

template <class B>
bool TrainerFor<B>::measureNoise(uint16_t& worstUv) {
  worstUv = 0;
  for (uint8_t n = 0; n < kNodes; n++) {
    // Spread around the first reading (small numbers, float is enough).
    int32_t first = 0;
    float sum = 0, sumSq = 0;
    for (uint8_t i = 0; i < train::kNoiseReads; i++) {
      int32_t uv;
      if (!readNode(n, 1, uv)) return false;
      if (i == 0) first = uv;
      float d = static_cast<float>(uv - first);
      sum += d;
      sumSq += d * d;
    }
    float var = (sumSq - sum * sum / train::kNoiseReads) / (train::kNoiseReads - 1);
    uint16_t sd = var > 0 ? static_cast<uint16_t>(sqrtf(var) + 0.5f) : 0;
    train::calLine(hal_, EQ_FS("noise_"), FlashStr{kNodeName[n < kNumNodes ? n : 0]}, sd, EQ_FS("uV"));
    if (sd > worstUv) worstUv = sd;
  }
  return true;
}

// Time for every node to land within bandUv of where it ends up after a
// step: which = 0 steps the inputs (00 -> all ones), 1 steps the pumps
// (zero -> twice the nudge).
template <class B>
bool TrainerFor<B>::settleTime(uint8_t which, uint16_t bandUv, uint16_t& ms) {
  int32_t final[kNodes];
  uint8_t all = static_cast<uint8_t>((1u << kInputs) - 1);
  auto apply = [&](bool stepped) {
    if (which == 0) {
      applyInputs(stepped ? all : 0);
    } else {
      setPumps(stepped ? 2e-9f * cal_.nudgeNa : 0.0f);
    }
  };
  applyInputs(0);
  setPumps(0);
  apply(true);
  hal_.delayMs(train::kQuietMs);
  for (uint8_t n = 0; n < kNodes; n++) {
    if (!readNode(n, 8, final[n])) return false;
  }
  apply(false);
  hal_.delayMs(train::kQuietMs);
  apply(true);
  uint32_t t0 = hal_.millis();
  uint8_t goodRounds = 0;
  uint32_t firstGood = 0;
  ms = train::kSettleMaxMs;
  while (hal_.millis() - t0 < train::kSettleTimeoutMs) {
    uint32_t roundStart = hal_.millis();
    bool inside = true;
    for (uint8_t n = 0; n < kNodes; n++) {
      int32_t uv;
      if (!readNode(n, 1, uv)) return false;
      int32_t d = uv - final[n];
      if (d < 0) d = -d;
      if (d > bandUv) inside = false;
    }
    if (inside) {
      if (goodRounds == 0) firstGood = roundStart - t0;
      if (++goodRounds >= 2) {
        ms = static_cast<uint16_t>(firstGood);
        break;
      }
    } else {
      goodRounds = 0;
    }
  }
  apply(false);
  return true;
}

template <class B>
EQ_NOINLINE bool TrainerFor<B>::calibrate() {
  writeTaps();
  applyInputs(0);
  setPumps(0);
  hal_.delayMs(train::kQuietMs);

  // Noise, and the averaging that brings it to about train::kTargetSigmaUv.
  uint16_t noise;
  if (!measureNoise(noise)) return false;
  cal_.noiseUv = noise;
  // Rounding to 125 uV steps adds 36 uV rms on its own.
  float sigma = sqrtf(static_cast<float>(noise) * noise + 125.0f * 125.0f / 12.0f);
  float want = (sigma / train::kTargetSigmaUv) * (sigma / train::kTargetSigmaUv);
  uint8_t navg = want >= train::kNavgMax ? train::kNavgMax : static_cast<uint8_t>(ceilf(want));
  if (navg < train::kNavgMin) navg = train::kNavgMin;
  cal_.navg = navg;
  cal_.nudgeNa = sigma / sqrtf(navg) > 40.0f ? train::kBigNudgeNa : train::kNudgeNa;

  // Settling time: slowest of an input step and a pump step, plus half
  // again and 2 ms of margin.
  uint16_t band = static_cast<uint16_t>(4 * sigma > 250 ? 4 * sigma : 250);
  uint16_t tIn, tPump;
  if (!settleTime(0, band, tIn)) return false;
  if (!settleTime(1, band, tPump)) return false;
  uint16_t t = tIn > tPump ? tIn : tPump;
  uint32_t settle = static_cast<uint32_t>(t) * 3 / 2 + 2;
  if (settle < train::kSettleMinMs) settle = train::kSettleMinMs;
  if (settle > train::kSettleMaxMs) settle = train::kSettleMaxMs;
  cal_.settleMs = static_cast<uint16_t>(settle);

  train::calLine(hal_, EQ_FS("settle_inputs"), EQ_FS(""), tIn, EQ_FS("ms"));
  train::calLine(hal_, EQ_FS("settle_pumps"), EQ_FS(""), tPump, EQ_FS("ms"));
  train::calLine(hal_, EQ_FS("settle_used"), EQ_FS(""), cal_.settleMs, EQ_FS("ms"));
  train::calLine(hal_, EQ_FS("averaging"), EQ_FS(""), cal_.navg, EQ_FS("reads"));
  train::calLine(hal_, EQ_FS("nudge"), EQ_FS(""), cal_.nudgeNa, EQ_FS("nA"));
  train::calLine(hal_, EQ_FS("pump0_codes_per_uA"), EQ_FS(""), cal_.codesPerUa[0], EQ_FS("codes"));
  if (kPumps > 1) train::calLine(hal_, EQ_FS("pump1_codes_per_uA"), EQ_FS(""), cal_.codesPerUa[1], EQ_FS("codes"));
  rest();
  return true;
}

// ---------------- weights ----------------

template <class B>
void TrainerFor<B>::randomizeWeights(uint32_t seed) {
  uint32_t s = seed ? seed : 0x9E3779B9u;
  for (uint8_t k = 0; k < kWeights; k++) {
    // Middle fifth of the conductance range. A start spread over the whole
    // range left about 1 in 20 runs stuck for thousands of epochs in the
    // simulation; starting near the middle never did (0 of 660 runs).
    float u = (train::xorshift(s) >> 8) * (1.0f / 16777216.0f);
    g_[k] = gMin_ + (train::kInitLow + train::kInitSpan * u) * (gMax_ - gMin_);
  }
  rng_ = s;
  writeTaps();
}

template <class B>
void TrainerFor<B>::setTaps(const uint16_t* taps) {
  for (uint8_t k = 0; k < kWeights; k++) g_[k] = conductance(taps[k]);
  writeTaps();
}

template <class B>
uint16_t TrainerFor<B>::tap(uint8_t k) const { return conductanceToTap(net().rSeries, net().rWiper, net().rPotNominal, net().maxTap, g_[k]); }

template <class B>
void TrainerFor<B>::taps(uint16_t* out) const {
  for (uint8_t k = 0; k < kWeights; k++) out[k] = tap(k);
}

template <class B>
void TrainerFor<B>::writeTaps() {
  for (uint8_t k = 0; k < kWeights; k++) {
    NetWeight w = loadP(&net().weights[k]);
    pots_.write(w.pot, w.wiper, tap(k));
  }
}

template <class B>
void TrainerFor<B>::rest() {
  setPumps(0);
  hal_.releaseInputs();
}

// ---------------- training ----------------

template <class B>
bool TrainerFor<B>::expectHigh(const Sample& s) {
  return s.targetMv > (net().classHighMv + net().classLowMv) / 2;
}

// Free phase for sample i: drive its inputs, pumps at zero, read the
// prediction, score it. Returns false if the ADC stopped answering.
template <class B>
bool TrainerFor<B>::freePhase(uint8_t i, const Sample& s, float& err, EpochResult& r) {
  applyInputs(s.inputs);
  setPumps(0);
  hal_.delayMs(cal_.settleMs);
  int32_t pred;
  if (!predictUv(pred)) {
    r.ok = false;
    return false;
  }
  r.predUv[i] = pred;
  // How far past its threshold (negative: on the wrong side).
  int32_t m = expectHigh(s) ? pred - static_cast<int32_t>(net().classHighMv) * 1000
                            : static_cast<int32_t>(net().classLowMv) * 1000 - pred;
  if (i == 0 || m < r.marginUv) r.marginUv = m;
  err = s.targetMv * 1e-3f - pred * 1e-6f;
  r.loss += 0.5f * err * err;
  if (m > train::kPassMarginMv * 1000L) {
    r.okMask |= static_cast<uint8_t>(1u << i);
  } else {
    r.correct = false;
  }
  return true;
}

template <class B>
bool TrainerFor<B>::evaluate(EpochResult& r) {
  r = EpochResult();
  r.correct = true;
  for (uint8_t i = 0; i < kSamples; i++) {
    Sample s = sample(i);
    float err;
    if (!freePhase(i, s, err, r)) return false;
  }
  return true;
}

template <class B>
EQ_NOINLINE bool TrainerFor<B>::epoch(EpochResult& r) {
  float grad[kWeights];
  for (uint8_t k = 0; k < kWeights; k++) grad[k] = 0;
  r = EpochResult();
  r.correct = true;
  const float nudge = cal_.nudgeNa * 1e-9f;
  for (uint8_t i = 0; i < kSamples; i++) {
    Sample s = sample(i);
    float err;
    if (hooks) {
      if (hooks->stopRequested()) {
        r.stopped = true;
        return false;
      }
      hooks->onSample(i, expectHigh(s));
    }
    if (!freePhase(i, s, err, r)) return false;

    // Fixed nudge current, direction from the error: b = I / |error|.
    float absErr = err < 0 ? -err : err;
    if (absErr < 1e-3f) absErr = 1e-3f;
    float b = nudge / absErr;
    int32_t vPlus[kNodes], vMinus[kNodes];
    setPumps(b * err);
    hal_.delayMs(cal_.settleMs);
    if (!readAll(vPlus)) {
      r.ok = false;
      return false;
    }
    setPumps(-b * err);
    hal_.delayMs(cal_.settleMs);
    if (!readAll(vMinus)) {
      r.ok = false;
      return false;
    }
    for (uint8_t k = 0; k < kWeights; k++) {
      NetWeight w = loadP(&net().weights[k]);
      float dp = terminalVolts(w.a, s.inputs, vPlus) - terminalVolts(w.b, s.inputs, vPlus);
      float dn = terminalVolts(w.a, s.inputs, vMinus) - terminalVolts(w.b, s.inputs, vMinus);
      grad[k] += (dp * dp - dn * dn) / (4.0f * b);
    }
  }
  setPumps(0);
  for (uint8_t k = 0; k < kWeights; k++) {
    float g = g_[k] - learningRate * grad[k];
    if (g < gMin_) g = gMin_;
    if (g > gMax_) g = gMax_;
    g_[k] = g;
  }
  writeTaps();
  return true;
}

template <class B>
EQ_NOINLINE TrainResult TrainerFor<B>::run(uint16_t maxEpochs, uint16_t logEvery) {
  TrainResult res;
  uint8_t streak = 0;
  uint16_t cur[kWeights], best[kWeights];
  float bestLoss = 1e9f;
  bool haveBest = false;
  float tryGoal = 1e9f;   // loss that counts as progress in this try
  uint16_t flat = 0;      // epochs since this try last improved
  uint16_t sinceRight = 0;  // epochs since this try was first right (0 = not yet)
  if (logEvery) {
    Network n = net();
    n.samples += function() * kSamples;
    train::logCases(hal_, n);
  }
  for (uint16_t e = 0; e < maxEpochs; e++) {
    taps(cur);  // the weights this epoch measures
    EpochResult r;
    bool ok = epoch(r);
    if (!ok) {
      res.stopped = r.stopped;
      break;
    }
    res.last = r;
    res.epochs = e + 1;
    if (sinceRight || r.correct) sinceRight++;
    streak = r.marginUv >= goodMarginMv * 1000L ? streak + 1 : 0;
    bool done = r.correct && (streak >= train::kPassStreak || sinceRight > train::kPolishEpochs);
    // Kept weights: the epoch that passed, else the best over all tries
    // (right first, then lowest loss).
    if (done || !haveBest || (r.correct && !res.bestCorrect) ||
        (r.correct == res.bestCorrect && r.loss < bestLoss)) {
      haveBest = true;
      res.bestCorrect = r.correct;
      bestLoss = r.loss;
      for (uint8_t k = 0; k < kWeights; k++) best[k] = cur[k];
    }
    if (logEvery && (e % logEvery == 0 || done || e + 1 == maxEpochs)) train::logEpoch(hal_, e + 1, r, kSamples, cal_);
    if (done) {
      res.passed = true;
      break;
    }
    // Stuck in a wrong answer: start this try again from fresh weights.
    if (r.loss < tryGoal) {
      tryGoal = r.loss * (1.0f - train::kStallGain);
      flat = 0;
    } else if (++flat >= train::kStallEpochs && !r.correct && res.restarts < maxRestarts) {
      res.restarts++;
      if (logEvery) {
        Line l;
        l.str(EQ_FS("TRAIN,restart,")).u32(e + 1).chr(',').u32(res.restarts);
        hal_.println(l.c_str());
      }
      randomizeWeights(rng_);
      tryGoal = 1e9f;
      flat = 0;
      sinceRight = 0;
    }
  }
  if (haveBest) setTaps(best);
  rest();
  return res;
}

}  // namespace eqprop
