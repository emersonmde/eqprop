#include "controller.h"

#include "report.h"

namespace eqprop {

using namespace ui;

namespace {
void say(Hal& hal, FlashStr s) {
  Line l;
  l.str(s);
  hal.println(l.c_str());
}
}  // namespace

int8_t Button::state() {
  uint16_t raw = hal_.readButton();
  if (raw < kPressedBelow) return 1;
  if (raw > kReleasedAbove) return 0;
  return -1;
}

void Button::begin() { down_ = state() != 0; }

bool Button::pressed() {
  int8_t s = state();
  if (s < 0 || (s == 1) == down_) return false;
  for (uint8_t t = 0; t < kStableMs; t += kPollStepMs) {
    hal_.delayMs(kPollStepMs);
    if (state() != s) return false;
  }
  down_ = s == 1;
  return down_;
}

void Controller::begin(const PostResult& post) {
  button_.begin();
  trainer_.begin(post);
  restored_ = restoreSaved();
  trainer_.rest();
  setLight(restored_ ? kLightTrained : kLightReady);
}

void Controller::setLight(Light l) {
  light_ = l;
  flashOn_ = l != kLightTrained;  // ready: steady on; fault: flash starts on
  flash_.start(l != kLightFault, hal_.millis());
  hal_.setLed(flashOn_);
}

bool Controller::restoreSaved() {
  WeightStore store(hal_, net_);
  uint16_t taps[kMaxNetWeights];
  Calibration cal = trainer_.calibration();
  uint8_t s = store.load(taps, cal);
  Line l;
  l.str(EQ_FS("WEIGHTS,")).str(s == store::kOk ? EQ_FS("restored,") : EQ_FS("none,")).u32(s);
  hal_.println(l.c_str());
  if (s != store::kOk) return false;
  // Keep this power-on's measured pump zero; take the rest from EEPROM.
  const Calibration& now = trainer_.calibration();
  for (uint8_t p = 0; p < kMaxPumps; p++) cal.dacZero[p] = now.dacZero[p];
  trainer_.setCalibration(cal);
  trainer_.setTaps(taps);
  trainer_.rest();
  if (mode_ == kIdle) setLight(kLightTrained);
  return true;
}

void Controller::poll() {
  if (light_ == kLightFault) {
    bool on = flash_.ledOn(hal_.millis());
    if (on != flashOn_) hal_.setLed(flashOn_ = on);
  }
  if (mode_ == kIdle && button_.pressed()) {
    uint32_t seed = hal_.millis();
    for (uint8_t i = 0; i < 4; i++) seed = seed * 31 + hal_.readBandgap() + hal_.readButton();
    train(seed);
  }
}

void Controller::onSample(uint8_t, bool expectHigh) { hal_.setLed(expectHigh); }

bool Controller::stopRequested() { return button_.pressed(); }

void Controller::showPass() {
  for (uint8_t i = 0; i < kPassBlinks; i++) {
    hal_.setLed(true);
    hal_.delayMs(kPassBlinkMs);
    hal_.setLed(false);
    hal_.delayMs(kPassBlinkMs);
  }
}

TrainResult Controller::train(uint32_t seed) {
  mode_ = kTraining;
  trained_ = true;
  hal_.setLed(false);
  say(hal_, EQ_FS("MODE,training"));
  TrainResult r;
  bool calibrated = trainer_.calibrate();
  if (calibrated) {
    trainer_.randomizeWeights(seed);
    trainer_.hooks = this;
    r = trainer_.run(maxEpochs, 1);
    trainer_.hooks = nullptr;
  }
  // run() has left the best weights on the pots, pumps at zero and the
  // inputs back on SW1/SW2: the board is in inference.
  hal_.setLed(false);
  bool failed = !r.passed && !r.stopped;
  Line l;
  l.str(EQ_FS("TRAIN,done,")).u32(r.epochs).chr(',');
  if (!failed) {
    l.str(r.passed ? EQ_FS("PASS") : EQ_FS("STOPPED"));
  } else {
    // The run ended by itself without passing: say why.
    l.str(EQ_FS("FAIL,"));
    l.str(!calibrated ? EQ_FS("calibration")
          : r.epochs >= maxEpochs ? EQ_FS("epoch-limit")
                                  : EQ_FS("measurement"));
  }
  hal_.println(l.c_str());
  // Keep weights only from a pass, or from a stop whose best weights got
  // every case right. A failed run saves nothing.
  bool keep = r.passed || (r.stopped && r.bestCorrect);
  if (keep) {
    uint16_t taps[kMaxNetWeights];
    trainer_.taps(taps);
    WeightStore(hal_, net_).save(taps, trainer_.calibration());
    say(hal_, EQ_FS("WEIGHTS,saved"));
  }
  if (r.passed) showPass();
  mode_ = kIdle;
  setLight(failed ? kLightFault : keep ? kLightTrained : kLightReady);
  say(hal_, EQ_FS("MODE,inference"));
  return r;
}

}  // namespace eqprop
