// Firmware-in-the-loop bridge (sim/realistic, README part 3).
//
// Runs the Nano firmware's own code (self-test, Controller, Trainer, drivers,
// EEPROM store; the repo's firmware/lib/eqprop_core, built unchanged) against the
// realistic board model in Python. This file is the HAL: it speaks the chips'
// SPI and I2C protocols byte for byte (MCP4251, MCP4822, ADS1115), keeps the
// board's digital state, and charges every call the time it takes on the real
// Nano (16 MHz, SPI 1 MHz, I2C 400 kHz, serial 115200). Each ADS1115
// conversion asks Python for its code, given the conversion window; Python
// solves the analog network (DC model + settling + supply effects + noise).
//
// Firmware sources are not modified. To read the trainer's conductance
// accumulators for the arithmetic cross-check, this translation unit opens
// the trainer's private members with a #define before including trainer.h
// (test access only; the class layout is unchanged).
// Every system header the firmware headers use is included first, so the
// #define below reaches only the firmware's own headers (libstdc++ and libc++).
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define private public  // firmware headers only (see top comment)
#include "board_map.h"
#include "controller.h"
#include "drivers.h"
#include "hal.h"
#include "self_test.h"
#include "trainer.h"
#include "weights_store.h"
#undef private

using namespace eqprop;

extern "C" {

struct FwState {
  double t_us;          // board time now
  double t_change_us;   // last change of anything analog (taps, DAC, inputs)
  uint16_t taps[16];    // per weight W1..W16 (board map order)
  uint16_t dac_code[2];
  uint8_t dac_active[2];
  uint8_t driven, x1, x2;  // Nano driving MUX_A/B, and the resulting input bits
  uint8_t sw1, sw2;
  uint8_t led;
};

typedef int (*convert_cb)(int mux, int pga, double t0_us, double t1_us);
typedef int (*sense_cb)(int which);
typedef int (*bandgap_cb)(void);
typedef void (*led_cb)(double t_us, int on);
static led_cb g_selcb = nullptr;  // select-line fight current: (t_us, lines), set by fw_set_selcb
typedef void (*line_cb)(double t_us, const char* line);
typedef void (*gsnap_cb)(double t_us, const float* g, int n);

struct FwConfig {
  double ads_clock;        // actual / nominal ADS1115 data rate (datasheet +-10%)
  double press_at_ms;      // SW3 press (after boot), held for press_ms
  double press_ms;
  uint32_t max_epochs;     // 0 = firmware default (3000)
  int sw1, sw2;            // switch positions
};

struct FwResult {
  int post_passed;
  int post_first_fail, post_fail_mask, post_warn_mask, post_warn_count, post_skip_mask;
  int rail_mv, rail_nodes_mv;
  int dac_zero[2], dac_zero_measured[2], pump_swing_uv[2];
  int settle_ms, navg, nudge_na, noise_uv, codes_per_ua[2], rail_uv;
  double t_boot_done_us, t_train_start_us, t_end_us;
  int taps[16];
  int conversions, spi_writes, eeprom_writes;
};

FwState g_state;
FwState* fw_state() { return &g_state; }

}  // extern "C"

namespace {

// Time costs on the Nano, microseconds.
constexpr double kSpiUs = 26;          // beginTransaction, CS, 16 bits at 1 MHz, CS, end
constexpr double kLedUs = 4;
constexpr double kI2cBaseUs = 20;      // start, stop, driver overhead
constexpr double kI2cByteUs = 22.5;    // 9 bits at 400 kHz
constexpr double kAnalogReadUs = 112;  // 13 ADC clocks at 125 kHz + overhead
constexpr double kSerialCharUs = 86.8; // 10 bits at 115200
constexpr int kSerialBuffer = 64;
constexpr double kEepromWriteUs = 3400;
constexpr double kLoopUs = 30;         // one pass of loop() when idle

class BridgeHal final : public Hal {
 public:
  convert_cb convert = nullptr;
  sense_cb sense = nullptr;
  bandgap_cb bandgap = nullptr;
  led_cb ledcb = nullptr;
  line_cb line = nullptr;
  gsnap_cb gsnap = nullptr;
  Trainer* trainer = nullptr;
  FwConfig cfg{};
  double pressFrom = -1, pressTo = -1;
  int spiWrites = 0, eepromWrites = 0, conversions = 0;

  BridgeHal() {
    memset(&g_state, 0, sizeof(g_state));
    for (int k = 0; k < 16; k++) g_state.taps[k] = 128;  // MCP4251 power-on mid-scale
    for (auto& e : eeprom_) e = 0xFF;
  }
  void setSwitches(int s1, int s2) {
    g_state.sw1 = s1;
    g_state.sw2 = s2;
    inputsChanged();
  }
  void advance(double us) { g_state.t_us += us; }

  // ---------------- SPI ----------------
  uint16_t spi16(uint8_t dev, uint16_t word) override {
    advance(kSpiUs + (led_ ? kLedUs : 0));
    if (dev == kDacU14) {
      int ch = (word >> 15) & 1;
      g_state.dac_active[ch] = (word >> 12) & 1;
      g_state.dac_code[ch] = word & 0x0FFF;
      g_state.t_change_us = g_state.t_us;
      return 0xFFFF;  // no SDO, MISO pulled up
    }
    if (dev >= kNumPots) return 0xFFFF;
    uint8_t addr = (word >> 12) & 0x0F;
    uint8_t cmd = (word >> 10) & 0x03;
    uint16_t data = word & 0x01FF;
    bool valid = addr == 0 || addr == 1 || addr == 4 || addr == 5;
    if (cmd == 0 && addr == 5) valid = false;
    if (!valid) return 0xFDFF;
    if (cmd == 0) {
      if (addr <= 1) {
        uint16_t v = data > 256 ? 256 : data;
        int k = weightOf(dev, addr);
        if (k >= 0) {
          if (g_state.taps[k] != v) g_state.t_change_us = g_state.t_us;
          g_state.taps[k] = v;
          spiWrites++;
          // After the last weight of a full write (writeTaps), snapshot the
          // trainer's float conductances for the arithmetic cross-check.
          if (k == 15 && trainer && gsnap) {
            gsnap(g_state.t_us, trainer->g_, Trainer::kWeights);
          }
        } else {
          wiperSpare_[dev][addr] = v;
        }
      }
      return 0xFFFF;
    }
    if (cmd == 3) {
      uint16_t v = 0x1FF;
      if (addr <= 1) {
        int k = weightOf(dev, addr);
        v = k >= 0 ? g_state.taps[k] : wiperSpare_[dev][addr];
      }
      return static_cast<uint16_t>(0xFE00 | v);
    }
    return 0xFFFF;
  }

  // ---------------- I2C (ADS1115) ----------------
  bool i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) override {
    advance(kI2cBaseUs + (len + 1) * kI2cByteUs);
    if (addr != kAdsAddress || len == 0) return false;
    ptr_ = data[0] & 0x03;
    if (len == 3) {
      uint16_t v = static_cast<uint16_t>((data[1] << 8) | data[2]);
      switch (ptr_) {
        case 1:
          if (v & 0x8000) start(v);
          config_ = v & 0x7FFF;
          break;
        case 2: lo_ = v; break;
        case 3: hi_ = v; break;
        default: break;
      }
    }
    return true;
  }
  bool i2cRead(uint8_t addr, uint8_t* data, uint8_t len) override {
    advance(kI2cBaseUs + (len + 1) * kI2cByteUs);
    if (addr != kAdsAddress || len != 2) return false;
    uint16_t v = 0;
    switch (ptr_) {
      case 0: v = conv_; break;
      case 1: v = static_cast<uint16_t>(config_ | (g_state.t_us >= readyAt_ ? 0x8000 : 0)); break;
      case 2: v = lo_; break;
      default: v = hi_; break;
    }
    data[0] = static_cast<uint8_t>(v >> 8);
    data[1] = static_cast<uint8_t>(v & 0xFF);
    return true;
  }

  // ---------------- inputs, Nano ADC ----------------
  void driveInputs(bool x1, bool x2) override {
    advance(6);
    driven_ = true;
    dx1_ = x1;
    dx2_ = x2;
    inputsChanged();
  }
  void releaseInputs() override {
    advance(6);
    driven_ = false;
    inputsChanged();
  }
  uint16_t readInputSense(uint8_t which) override {
    advance(2 * kAnalogReadUs);
    return static_cast<uint16_t>(sense(which));
  }
  uint16_t readBandgap() override {
    advance(2000 + 2 * kAnalogReadUs);
    return static_cast<uint16_t>(bandgap());
  }
  void setLed(bool on) override {
    advance(kLedUs);
    if (on != led_ && ledcb) ledcb(g_state.t_us, on);
    led_ = on;
    g_state.led = on;
  }
  uint16_t readButton() override {
    advance(kAnalogReadUs);
    double ms = g_state.t_us / 1000.0;
    bool down = ms >= pressFrom && ms < pressTo;
    return down ? 12 : 1010;
  }
  uint8_t eepromRead(uint16_t addr) override {
    advance(1);
    return addr < 1024 ? eeprom_[addr] : 0xFF;
  }
  void eepromWrite(uint16_t addr, uint8_t v) override {
    advance(1);
    if (addr < 1024 && eeprom_[addr] != v) {
      eeprom_[addr] = v;
      eepromWrites++;
      advance(kEepromWriteUs);
    }
  }
  void delayMs(uint16_t ms) override { advance(ms * 1000.0); }
  uint32_t millis() override { return static_cast<uint32_t>(g_state.t_us / 1000.0); }
  void println(const char* s) override {
    // Serial.println: 64-byte transmit buffer drained at 115200 in the
    // background; the call blocks only while the buffer is full.
    double now = g_state.t_us;
    int n = static_cast<int>(strlen(s)) + 2;
    if (txEnd_ < now) txEnd_ = now;
    txEnd_ += n * kSerialCharUs;
    double backlog = (txEnd_ - now) / kSerialCharUs;
    if (backlog > kSerialBuffer) advance((backlog - kSerialBuffer) * kSerialCharUs);
    advance(20);
    if (line) line(g_state.t_us, s);
  }

 private:
  static int weightOf(int pot, int wiper) {
    for (int k = 0; k < 16; k++) {
      NetWeight w = loadP(&kBoardNetwork.weights[k]);  // native: plain memory
      if (w.pot == pot && w.wiper == wiper) return k;
    }
    return -1;
  }
  void inputsChanged() {
    // MUX_A/B: SW1/SW2 (SPDT to +5V/GND) through R_SW1/R_SW2 10k. A Nano pin driving a line
    // the other way from its switch carries ~0.5 mA from +5V; report the count of such lines.
    int nsel = driven_ ? (dx1_ != g_state.sw1) + (dx2_ != g_state.sw2) : 0;
    if (nsel != selLines_) {
      selLines_ = nsel;
      if (g_selcb) g_selcb(g_state.t_us, nsel);
    }
    uint8_t x1 = driven_ ? dx1_ : g_state.sw1;
    uint8_t x2 = driven_ ? dx2_ : g_state.sw2;
    if (x1 != g_state.x1 || x2 != g_state.x2) g_state.t_change_us = g_state.t_us;
    g_state.driven = driven_;
    g_state.x1 = x1;
    g_state.x2 = x2;
  }
  void start(uint16_t config) {
    static const double kSps[8] = {8, 16, 32, 64, 128, 250, 475, 860};
    int mux = (config >> 12) & 7, pga = (config >> 9) & 7, dr = (config >> 5) & 7;
    double tconv = 1e6 / (kSps[dr] * cfg.ads_clock);
    double t0 = g_state.t_us + 25;  // wake-up after the I2C stop
    double t1 = t0 + tconv;
    int code = convert(mux, pga, t0, t1);
    conversions++;
    conv_ = static_cast<uint16_t>(static_cast<int16_t>(code));
    readyAt_ = t1;
  }

  uint8_t eeprom_[1024];
  uint16_t wiperSpare_[8][2] = {};
  bool driven_ = false, dx1_ = false, dx2_ = false, led_ = false;
  int selLines_ = 0;
  uint8_t ptr_ = 0;
  uint16_t config_ = 0x8583 & 0x7FFF, lo_ = 0x8000, hi_ = 0x7FFF, conv_ = 0;
  double readyAt_ = 0;
  double txEnd_ = 0;
};

}  // namespace

extern "C" void fw_set_selcb(led_cb cb) { g_selcb = cb; }

extern "C" int fw_run(const FwConfig* cfg, convert_cb cv, sense_cb se, bandgap_cb bg, led_cb lc,
                      line_cb ln, gsnap_cb gs, FwResult* out) {
  memset(out, 0, sizeof(*out));
  BridgeHal hal;
  hal.cfg = *cfg;
  hal.convert = cv;
  hal.sense = se;
  hal.bandgap = bg;
  hal.ledcb = lc;
  hal.line = ln;
  hal.gsnap = gs;
  hal.setSwitches(cfg->sw1, cfg->sw2);

  // ---- setup(), as src/main.cpp (Serial/Arduino calls replaced by the HAL)
  {
    Dac dac(hal);
    dac.write(kDacYP, 2500);
    dac.write(kDacYN, 2500);
  }
  hal.delayMs(250);
  hal.println("EQPROP,firmware,fwsim-bridge");
  SelfTest test(hal);
  PostResult post = test.run();
  StatusLight light;
  light.start(post.passed(), hal.millis());
  hal.setLed(light.ledOn(hal.millis()));
  Network net = loadP(&kBoardNetwork);

  out->post_passed = post.passed();
  out->post_first_fail = post.firstFail;
  out->post_fail_mask = post.failMask;
  out->post_warn_mask = post.warnMask;
  out->post_warn_count = post.warnCount;
  out->post_skip_mask = post.skipMask;
  out->rail_mv = post.railMv;
  out->rail_nodes_mv = post.railFromNodesMv;
  for (int c = 0; c < 2; c++) {
    out->dac_zero[c] = post.dacZero[c];
    out->dac_zero_measured[c] = post.dacZeroMeasured[c];
    out->pump_swing_uv[c] = post.pumpSwingUv[c];
  }
  out->t_boot_done_us = g_state.t_us;
  if (!post.passed()) {
    out->t_end_us = g_state.t_us;
    return 1;
  }

  // ---- loop(): Controller::begin, then SW3 pressed once.
  Trainer trainer(hal);
  hal.trainer = &trainer;
  Controller app(hal, trainer, net);
  if (cfg->max_epochs) app.maxEpochs = static_cast<uint16_t>(cfg->max_epochs);
  app.begin(post);
  double t0 = g_state.t_us / 1000.0;
  hal.pressFrom = t0 + cfg->press_at_ms;
  hal.pressTo = hal.pressFrom + cfg->press_ms;
  bool trained = false;
  while (g_state.t_us / 1000.0 < hal.pressTo + 1000.0) {
    if (!trained && g_state.t_us / 1000.0 >= hal.pressFrom) out->t_train_start_us = g_state.t_us;
    app.poll();
    if (app.trainedSinceBoot()) {
      trained = true;
      break;
    }
    hal.advance(kLoopUs);
  }
  const Calibration& cal = trainer.calibration();
  out->settle_ms = cal.settleMs;
  out->navg = cal.navg;
  out->nudge_na = cal.nudgeNa;
  out->noise_uv = cal.noiseUv;
  out->codes_per_ua[0] = cal.codesPerUa[0];
  out->codes_per_ua[1] = cal.codesPerUa[1];
  out->rail_uv = cal.railUv;
  for (int k = 0; k < 16; k++) out->taps[k] = g_state.taps[k];
  out->t_end_us = g_state.t_us;
  out->conversions = hal.conversions;
  out->spi_writes = hal.spiWrites;
  out->eeprom_writes = hal.eepromWrites;
  return trained ? 0 : 2;
}
