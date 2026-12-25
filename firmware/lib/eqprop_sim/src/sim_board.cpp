#include "sim_board.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "board_map.h"

namespace eqprop {
namespace sim {

namespace {
// Weight k connects terminal kConn[k][0] to kConn[k][1]. Terminals 0..5 are
// the sources X1, X1_COMP, X2, X2_COMP, V_LOW, V_HIGH; 6..9 are the nodes
// H1, H2, YP, YN. Same order as sim/eqprop/network.py.
const int kConn[16][2] = {{0, 6}, {0, 7}, {1, 6}, {1, 7}, {2, 6}, {2, 7}, {3, 6}, {3, 7},
                          {4, 6}, {4, 7}, {5, 6}, {5, 7}, {6, 8}, {6, 9}, {7, 8}, {7, 9}};

// Solve a 4x4 linear system in place (Gaussian elimination, partial pivot).
void solve4(double a[4][4], double b[4], double x[4]) {
  for (int c = 0; c < 4; c++) {
    int p = c;
    for (int r = c + 1; r < 4; r++)
      if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
    for (int k = 0; k < 4; k++) std::swap(a[c][k], a[p][k]);
    std::swap(b[c], b[p]);
    for (int r = c + 1; r < 4; r++) {
      double f = a[r][c] / a[c][c];
      for (int k = c; k < 4; k++) a[r][k] -= f * a[c][k];
      b[r] -= f * b[c];
    }
  }
  for (int r = 3; r >= 0; r--) {
    double s = b[r];
    for (int k = r + 1; k < 4; k++) s -= a[r][k] * x[k];
    x[r] = s / a[r][r];
  }
}
// Extra seed offset from the environment (EQPROP_SIM_SEED, default 0), so
// the whole test suite can be rerun with other noise sequences to check
// that no test passes only by a lucky seed.
uint32_t seedOffset() {
  const char* e = std::getenv("EQPROP_SIM_SEED");
  return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 10)) : 0;
}
// The board's weight table (native builds keep it in ordinary memory).
const NetWeight& kXorWeightTable(int k) { return kBoardNetwork.weights[k]; }
}  // namespace

Board::Board(const Config& c) : cfg_(c), rng_(c.seed + seedOffset()) {
  for (auto& p : wiper_) p[0] = p[1] = 128;  // MCP4251 power-on mid-scale
  for (auto& e : eeprom_) e = 0xFF;          // erased
  solve(target_);
  for (int i = 0; i < 4; i++) from_[i] = target_[i];
  dirty_ = false;
}

// Standard normal sample. Written out (Box-Muller from mt19937's raw
// output, which the C++ standard fixes) rather than
// std::normal_distribution, whose sequence differs between C++ libraries:
// the tests then see the same noise on Linux (libstdc++) and macOS (libc++).
double Board::gauss() {
  if (haveSpare_) {
    haveSpare_ = false;
    return spare_;
  }
  const double k = 1.0 / 4294967296.0;  // 2^-32
  double u1 = (static_cast<double>(rng_()) + 1.0) * k;  // (0, 1]
  double u2 = static_cast<double>(rng_()) * k;          // [0, 1)
  double r = std::sqrt(-2.0 * std::log(u1));
  double a = 6.283185307179586 * u2;
  spare_ = r * std::sin(a);
  haveSpare_ = true;
  return r * std::cos(a);
}

void Board::nodeVoltages(double v[4]) {
  if (dirty_) {
    solve(target_);
    dirty_ = false;
  }
  double k = cfg_.settleTauMs > 0 ? std::exp(-(double)(now_ - tChange_) / cfg_.settleTauMs) : 0;
  for (int i = 0; i < 4; i++) v[i] = target_[i] + (from_[i] - target_[i]) * k;
}

void Board::changed() {
  double v[4];
  nodeVoltages(v);  // where the nodes are now
  for (int i = 0; i < 4; i++) from_[i] = v[i];
  tChange_ = now_;
  dirty_ = true;
}

double Board::truePrediction(bool x1, bool x2) {
  bool d = driven_, d1 = drivenX1_, d2 = drivenX2_;
  bool a0 = dacActive_[0], a1 = dacActive_[1];
  uint16_t c0 = dacCode_[0], c1 = dacCode_[1];
  driven_ = true; drivenX1_ = x1; drivenX2_ = x2;
  // Pumps at exactly zero current: solve with a temporary gain of 0.
  double v[4];
  double g = cfg_.pumpGain;
  cfg_.pumpGain = 0;
  solve(v);
  cfg_.pumpGain = g;
  driven_ = d; drivenX1_ = d1; drivenX2_ = d2;
  dacActive_[0] = a0; dacActive_[1] = a1; dacCode_[0] = c0; dacCode_[1] = c1;
  return (v[2] + cfg_.bufferOffset[2]) - (v[3] + cfg_.bufferOffset[3]);
}

// ---------------- SPI ----------------

void Board::writePot(int pot, uint8_t addr, uint16_t value) {
  if (pot == cfg_.stuckPot) return;
  if (addr > 1) return;
  wiper_[pot][addr] = std::min<uint16_t>(value, 256);  // > 256 clamps to full scale
}

uint16_t Board::spi16(uint8_t dev, uint16_t word) {
  changed();
  if (dev == kDacU14) {
    if (cfg_.missingDac) return 0xFFFF;
    int ch = (word >> 15) & 1;
    dacActive_[ch] = (word >> 12) & 1;
    dacCode_[ch] = word & 0x0FFF;
    return 0xFFFF;  // MCP4822 has no SDO; MISO pulled up
  }
  int pot = dev;
  if (pot == cfg_.missingPot) return 0xFFFF;
  uint8_t addr = (word >> 12) & 0x0F;
  uint8_t cmd = (word >> 10) & 0x03;
  uint16_t data = word & 0x01FF;
  bool valid = addr == 0 || addr == 1 || addr == 4 || addr == 5;
  if (cmd == 0 && addr == 5) valid = false;  // STATUS is read-only
  uint16_t resp = valid ? 0xFFFF : 0xFDFF;  // bit 9 = CMDERR (1 = valid)
  if (!valid) return resp;
  if (cmd == 0) {
    writePot(pot, addr, data);
    if (pot == cfg_.csShortA) writePot(cfg_.csShortB, addr, data);
    if (pot == cfg_.csShortB) writePot(cfg_.csShortA, addr, data);
  } else if (cmd == 3) {
    uint16_t v = addr <= 1 ? wiper_[pot][addr] : 0x1FF;
    if (pot == cfg_.csShortA || pot == cfg_.csShortB) {
      // Both chips drive MISO; a low bit from either wins.
      int other = pot == cfg_.csShortA ? cfg_.csShortB : cfg_.csShortA;
      if (addr <= 1) v &= wiper_[other][addr];
    }
    resp = static_cast<uint16_t>(0xFE00 | v);
  }
  return resp;
}

// ---------------- I2C (ADS1115) ----------------

bool Board::adcGone() const {
  // A lost ADC (or stuck bus) costs the driver its 3 ms timeout per call.
  bool back = cfg_.adcBackAtMs && now_ >= cfg_.adcBackAtMs;
  return cfg_.missingAdc || (cfg_.adcLostAtMs && now_ >= cfg_.adcLostAtMs && !back);
}

bool Board::timedOut() {
  now_ += 3;
  return false;
}

bool Board::i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) {
  if (adcGone()) return timedOut();
  if (addr != kAdsAddress || len == 0) return false;
  adsPointer_ = data[0] & 0x03;
  if (len == 3) {
    uint16_t v = static_cast<uint16_t>((data[1] << 8) | data[2]);
    switch (adsPointer_) {
      case 1:
        if (v & 0x8000) startConversion(v);
        adsConfig_ = v & 0x7FFF;
        break;
      case 2: adsLo_ = v; break;
      case 3: adsHi_ = v; break;
      default: break;
    }
  }
  return true;
}

bool Board::i2cRead(uint8_t addr, uint8_t* data, uint8_t len) {
  if (adcGone()) return timedOut();
  if (addr != kAdsAddress || len != 2) return false;
  uint16_t v = 0;
  switch (adsPointer_) {
    case 0: v = adsConv_; break;
    case 1: v = static_cast<uint16_t>(adsConfig_ | (now_ >= adsReadyAt_ && !cfg_.adcStuckBusy ? 0x8000 : 0)); break;
    case 2: v = adsLo_; break;
    default: v = adsHi_; break;
  }
  data[0] = static_cast<uint8_t>(v >> 8);
  data[1] = static_cast<uint8_t>(v & 0xFF);
  return true;
}

void Board::startConversion(uint16_t config) {
  static const double kFsr[8] = {6.144, 4.096, 2.048, 1.024, 0.512, 0.256, 0.256, 0.256};
  static const uint16_t kMs[8] = {125, 63, 32, 16, 8, 4, 3, 2};
  int mux = (config >> 12) & 7, pga = (config >> 9) & 7, dr = (config >> 5) & 7;
  double v[4];
  nodeVoltages(v);
  for (int i = 0; i < 4; i++) v[i] += cfg_.bufferOffset[i];
  conversions_++;
  if (cfg_.swapAdcH1H2) std::swap(v[0], v[1]);
  double in;
  switch (mux) {
    case 0: in = v[0] - v[1]; break;
    case 1: in = v[0] - v[3]; break;
    case 2: in = v[1] - v[3]; break;
    case 3: in = v[2] - v[3]; break;
    default: in = v[mux - 4]; break;
  }
  double lsb = kFsr[pga] / 32768.0;
  double code = std::round((in + gauss() * cfg_.adcNoiseLsb * 125e-6) / lsb);
  code = std::max(-32768.0, std::min(32767.0, code));
  adsConv_ = static_cast<uint16_t>(static_cast<int16_t>(code));
  adsReadyAt_ = now_ + kMs[dr];
}

// ---------------- inputs and Nano ADC ----------------

uint16_t Board::readButton() {
  if (buttonRawOverride != 0xFFFF) return buttonRawOverride;
  bool down = false;
  for (const Press& p : presses_) {
    if (now_ >= p.from && now_ < p.to) {
      down = true;
      // Contact chatter just after pressing and releasing.
      if (p.bounce && (now_ - p.from < p.bounce)) down = (now_ - p.from) % 2 == 0;
    } else if (p.bounce && now_ >= p.to && now_ - p.to < p.bounce) {
      down = (now_ - p.to) % 2 == 0;
    }
  }
  return down ? 12 : 1010;
}

void Board::driveInputs(bool x1, bool x2) {
  drives_.push_back({x1, x2, led_});
  changed();
  driven_ = true;
  drivenX1_ = x1;
  drivenX2_ = x2;
}
void Board::releaseInputs() {
  changed();
  driven_ = false;
}
bool Board::x1High() const {
  if (cfg_.muxStuckLow) return false;
  return driven_ ? drivenX1_ : cfg_.switchX1;
}
bool Board::x2High() const { return driven_ ? drivenX2_ : cfg_.switchX2; }

uint16_t Board::readInputSense(uint8_t which) {
  bool high = which ? x2High() : x1High();
  double v = high ? vHigh() : vLow();
  return static_cast<uint16_t>(std::lround(v / cfg_.rail * 1023.0));
}

uint16_t Board::readBandgap() {
  return static_cast<uint16_t>(std::max(1L, std::lround(cfg_.bandgap * 1023.0 / cfg_.rail)));
}

// ---------------- analog model ----------------

double Board::pumpCurrent(int ch) const {
  if (ch == 0 && cfg_.deadPumpYP) return 0;
  double vdac = dacActive_[ch] ? dacCode_[ch] * 0.001 * cfg_.dacGain : 0.0;
  return 2e-6 * cfg_.pumpGain * (vdac - vMidPump());
}

double Board::trueZeroCode() const { return vMidPump() / (0.001 * cfg_.dacGain); }

void Board::solve(double v[4]) const {
  double src[6];
  bool x1 = x1High(), x2 = x2High();
  src[0] = x1 ? vHigh() : vLow();
  src[1] = x1 ? vLow() : vHigh();
  src[2] = x2 ? vHigh() : vLow();
  src[3] = x2 ? vLow() : vHigh();
  src[4] = vLow();
  src[5] = vHigh();
  double g[16];
  for (int k = 0; k < 16; k++) {
    const NetWeight& loc = kXorWeightTable(k);
    double tap = wiper_[loc.pot][loc.wiper];
    // A to the tied W/B: string above the tap, plus the string below it
    // shunted by the wiper (MCP4251 with W tied to B).
    double x = cfg_.rab[loc.pot] * tap / 256.0;
    double r = cfg_.rSeries + (cfg_.rab[loc.pot] - x) + cfg_.rWiper * x / (cfg_.rWiper + x);
    g[k] = k == cfg_.openWeight ? 1e-12 : 1.0 / r;
  }
  double vmid[2] = {cfg_.rail / 2 * (1 + cfg_.vMidH1Err), cfg_.rail / 2 * (1 + cfg_.vMidH2Err)};
  double inj[4] = {0, 0, pumpCurrent(0), pumpCurrent(1)};
  for (int i = 0; i < 4; i++) v[i] = cfg_.rail / 2;
  for (int it = 0; it < 200; it++) {
    double all[10];
    for (int i = 0; i < 6; i++) all[i] = src[i];
    for (int i = 0; i < 4; i++) all[6 + i] = v[i];
    double F[4] = {inj[0], inj[1], inj[2], inj[3]};
    double J[4][4] = {};
    for (int k = 0; k < 16; k++) {
      int a = kConn[k][0], b = kConn[k][1];
      double c = (all[a] - all[b]) * g[k];  // current a -> b
      if (b >= 6) { F[b - 6] += c; J[b - 6][b - 6] -= g[k]; }
      if (a >= 6) { F[a - 6] -= c; J[a - 6][a - 6] -= g[k]; }
      if (a >= 6 && b >= 6) { J[b - 6][a - 6] += g[k]; J[a - 6][b - 6] += g[k]; }
    }
    for (int k = 0; k < 2; k++) {
      double x = (v[k] - vmid[k]) / cfg_.diodeNVt;
      F[k] += -2 * cfg_.diodeIs * std::sinh(x);
      J[k][k] += -2 * cfg_.diodeIs * std::cosh(x) / cfg_.diodeNVt;
    }
    double maxF = 0;
    for (double f : F) maxF = std::max(maxF, std::fabs(f));
    if (maxF < 1e-13) break;
    double rhs[4] = {-F[0], -F[1], -F[2], -F[3]}, dv[4];
    solve4(J, rhs, dv);
    for (int i = 0; i < 4; i++) v[i] += std::max(-0.2, std::min(0.2, dv[i]));
  }
}

}  // namespace sim
}  // namespace eqprop
