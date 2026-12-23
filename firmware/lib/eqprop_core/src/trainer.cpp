#include "trainer.h"

#include "report.h"

namespace eqprop {
namespace train {

uint16_t clampCode(int32_t c) {
  if (c < 0) return 0;
  if (c > mcp4822::kMaxCode) return mcp4822::kMaxCode;
  return static_cast<uint16_t>(c);
}

uint32_t xorshift(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

void calLine(Hal& hal, FlashStr name, FlashStr suffix, uint32_t value, FlashStr unit) {
  Line l;
  l.str(EQ_FS("CAL,")).str(name).str(suffix).chr(',').u32(value).chr(',').str(unit);
  hal.println(l.c_str());
}

void logEpoch(Hal& hal, uint16_t epoch, const EpochResult& r, uint8_t nSamples,
              const Calibration& cal) {
  Line l;
  l.str(EQ_FS("EPOCH,")).u32(epoch).chr(',');
  l.fixed(static_cast<int32_t>(r.loss * 1e6f + 0.5f), 6);
  l.chr(',').u32(cal.settleMs).chr(',').u32(cal.navg).chr(',').u32(cal.nudgeNa);
  for (uint8_t i = 0; i < nSamples; i++) {
    l.chr(',').fixed(r.predUv[i] / 100, 1);
    l.chr(',').chr((r.okMask >> i) & 1 ? '1' : '0');
  }
  hal.println(l.c_str());
}

void logCases(Hal& hal, const Network& net) {
  Line l;
  l.str(EQ_FS("CASES,")).i32(net.classHighMv).chr(',').i32(net.classLowMv);
  l.chr(',').u32(kPassMarginMv);
  for (uint8_t i = 0; i < net.nSamples; i++) {
    Sample s = loadP(&net.samples[i]);
    l.chr(',');
    for (uint8_t k = 0; k < net.nInputs; k++) l.chr((s.inputs >> k) & 1 ? '1' : '0');
    l.chr(':').i32(s.targetMv);
  }
  hal.println(l.c_str());
}

}  // namespace train
}  // namespace eqprop
