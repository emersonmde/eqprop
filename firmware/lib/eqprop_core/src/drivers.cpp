#include "drivers.h"

#include "board_map.h"

namespace eqprop {

// ---------------- Pots ----------------
static uint8_t wiperAddr(uint8_t wiper) {
  return wiper ? mcp4251::kAddrWiper1 : mcp4251::kAddrWiper0;
}

bool Pots::write(uint8_t pot, uint8_t wiper, uint16_t tap) {
  if (tap > mcp4251::kMaxTap) tap = mcp4251::kMaxTap;
  uint16_t r = hal_.spi16(pot, mcp4251::writeCommand(wiperAddr(wiper), tap));
  return mcp4251::commandValid(r);
}

bool Pots::read(uint8_t pot, uint8_t wiper, uint16_t& tap) {
  uint16_t r = hal_.spi16(pot, mcp4251::readCommand(wiperAddr(wiper)));
  tap = mcp4251::readValue(r);
  return mcp4251::commandValid(r);
}

void Pots::writeAll(uint16_t tap) {
  for (uint8_t p = 0; p < kNumPots; p++) {
    write(p, 0, tap);
    write(p, 1, tap);
  }
}

void Pots::writeWeights(const Network& net, const uint16_t* taps) {
  for (uint8_t k = 0; k < net.nWeights; k++) {
    NetWeight w = loadP(&net.weights[k]);
    write(w.pot, w.wiper, taps[k]);
  }
}

// ---------------- DAC ----------------
void Dac::write(uint8_t channel, uint16_t code) {
  if (code > mcp4822::kMaxCode) code = mcp4822::kMaxCode;
  hal_.spi16(kDacU14, mcp4822::writeCommand(channel, code));
}

// ---------------- ADC ----------------
namespace ads1115 {
uint32_t fullScaleMicrovolts(Pga pga) {
  switch (pga) {
    case kFsr6144: return 6144000UL;
    case kFsr4096: return 4096000UL;
    case kFsr2048: return 2048000UL;
    case kFsr1024: return 1024000UL;
    case kFsr512: return 512000UL;
    default: return 256000UL;
  }
}

// FSR/256 is a whole number of microvolts for every range (24000 at
// +-6.144 V down to 1000 at +-0.256 V), so code * FSR / 32768 is
// code * (FSR/256) / 128, which fits in 32 bits and gives exactly what
// 64-bit math would. (64-bit math pulled about 1 KB of helpers onto the
// Nano.)
namespace {
uint32_t fsrOver256(Pga pga) { return fullScaleMicrovolts(pga) / 256u; }
}  // namespace

int32_t codeToMicrovolts(int16_t code, Pga pga) {
  // Truncates toward zero, e.g. 125 uV per code at +-4.096 V.
  return static_cast<int32_t>(code) * static_cast<int32_t>(fsrOver256(pga)) / 128;
}

int32_t averageMicrovolts(int32_t sum, uint8_t count, Pga pga) {
  // Mean of `count` codes summing to `sum`, in uV, rounded half away from
  // zero: (|sum| * k + D/2) / D with k = FSR/256 and D = count * 128,
  // split so every intermediate stays far below 2^32.
  if (count == 0) count = 1;
  uint32_t s = sum < 0 ? static_cast<uint32_t>(-sum) : static_cast<uint32_t>(sum);
  uint32_t k = fsrOver256(pga);
  uint32_t a = (s / count) * k;  // <= 32768 * 24000
  uint32_t d = static_cast<uint32_t>(count) * 128u;
  uint32_t n = (a % 128u) * count + (s % count) * k;
  uint32_t uv = a / 128u + (n + d / 2) / d;
  return sum < 0 ? -static_cast<int32_t>(uv) : static_cast<int32_t>(uv);
}

uint16_t conversionMs(Rate rate) {
  static const uint16_t kMs[8] = {125, 63, 32, 16, 8, 4, 3, 2};
  return kMs[rate & 7u];
}
}  // namespace ads1115

bool Adc::readRegister(uint8_t reg, uint16_t& value) {
  uint8_t ptr = reg;
  if (!hal_.i2cWrite(kAdsAddress, &ptr, 1)) return false;
  uint8_t buf[2] = {0, 0};
  if (!hal_.i2cRead(kAdsAddress, buf, 2)) return false;
  value = static_cast<uint16_t>((buf[0] << 8) | buf[1]);
  return true;
}

bool Adc::writeRegister(uint8_t reg, uint16_t value) {
  uint8_t buf[3] = {reg, static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value & 0xFF)};
  return hal_.i2cWrite(kAdsAddress, buf, 3);
}

bool Adc::convert(ads1115::Mux mux, ads1115::Pga pga, ads1115::Rate rate, int16_t& code) {
  if (!writeRegister(ads1115::kRegConfig, ads1115::singleShotConfig(mux, pga, rate))) return false;
  uint16_t waitMs = ads1115::conversionMs(rate);
  hal_.delayMs(waitMs);
  // OS reads 0 while converting and 1 when done. Allow up to 4x the
  // nominal time (the ADS1115's clock is +-10%) plus I2C overhead.
  uint32_t start = hal_.millis();
  uint32_t limit = static_cast<uint32_t>(waitMs) * 4u + 5u;
  for (;;) {
    uint16_t cfg;
    if (!readRegister(ads1115::kRegConfig, cfg)) return false;
    if (cfg & 0x8000) break;
    if (hal_.millis() - start > limit) return false;
    hal_.delayMs(1);
  }
  uint16_t raw;
  if (!readRegister(ads1115::kRegConversion, raw)) return false;
  code = static_cast<int16_t>(raw);
  return true;
}

bool Adc::readMicrovolts(ads1115::Mux mux, ads1115::Pga pga, ads1115::Rate rate, uint8_t count,
                         int32_t& microvolts) {
  if (count == 0) count = 1;
  int32_t sum = 0;
  for (uint8_t i = 0; i < count; i++) {
    int16_t code;
    if (!convert(mux, pga, rate, code)) return false;
    sum += code;
  }
  // Average before converting so the result keeps sub-LSB resolution.
  microvolts = ads1115::averageMicrovolts(sum, count, pga);
  return true;
}

}  // namespace eqprop
