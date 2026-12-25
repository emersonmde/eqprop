// A simulated EqProp board for off-board tests (native builds only).
//
// It speaks the same SPI and I2C protocols as the real chips (MCP4251,
// MCP4822, ADS1115), so the drivers are tested byte for byte, and it
// solves the analog network (16 weights, two diode pairs, two Howland
// pumps) the same way as the repo's Python model in sim/eqprop. Faults
// can be switched on to check that the self-test catches them.
#pragma once
#include <stdint.h>

#include <random>
#include <string>
#include <vector>

#include "hal.h"

namespace eqprop {
namespace sim {

struct Config {
  double rail = 5.0;               // +5V net, volts
  double rab[8] = {100e3, 100e3, 100e3, 100e3, 100e3, 100e3, 100e3, 100e3};  // per pot
  double rWiper = 75.0;
  double rSeries = 2490.0;
  double diodeIs = 1e-7;           // BAT42W pair, repo model
  double diodeNVt = 1.1 * 0.02585;
  double vLowErr = 0, vHighErr = 0, vMidH1Err = 0, vMidH2Err = 0, vMidPumpErr = 0;  // fractions
  double bandgap = 1.1;            // volts
  double dacGain = 1.0;            // actual / nominal (nominal 1 mV per code)
  double pumpGain = 1.0;           // actual / nominal 2 uA/V (Howland resistor errors)
  double adcNoiseLsb = 0.3;        // Gaussian noise, in 125 uV steps at +-4.096 V
  // Input offset of each U17 buffer (H1, H2, YP, YN), volts. The buffers
  // feed both the ADC and the prediction comparator, so these show in
  // ADC readings and in truePrediction() alike.
  double bufferOffset[4] = {0, 0, 0, 0};
  double settleTauMs = 0.3;        // nodes approach a new state exponentially
  uint32_t seed = 1;
  bool switchX1 = false, switchX2 = false;  // SW1/SW2 positions (true = V_HIGH)

  // Faults.
  int missingPot = -1;     // this pot never answers (MISO pulled up)
  int stuckPot = -1;       // this pot ignores writes
  int csShortA = -1, csShortB = -1;  // two pots answer to each other's select
  bool missingAdc = false;
  bool adcStuckBusy = false;  // answers, but a conversion never finishes
  uint32_t adcLostAtMs = 0;   // from this board time on the ADC stops answering (0 = never)
  uint32_t adcBackAtMs = 0;   // and answers again from this time on (0 = never)
  bool missingDac = false;  // stays in power-on shutdown
  bool deadPumpYP = false;  // pump into YP gives no current
  bool swapAdcH1H2 = false;
  bool muxStuckLow = false;  // X1 never goes high
  int openWeight = -1;      // 0-based weight index that is open circuit
};

class Board final : public Hal {
 public:
  explicit Board(const Config& c);

  // Hal
  uint16_t spi16(uint8_t dev, uint16_t word) override;
  bool i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) override;
  bool i2cRead(uint8_t addr, uint8_t* data, uint8_t len) override;
  void driveInputs(bool x1High, bool x2High) override;
  void releaseInputs() override;
  uint16_t readInputSense(uint8_t which) override;
  uint16_t readBandgap() override;
  void setLed(bool on) override {
    if (on != led_) ledLog_.push_back({now_, on});
    led_ = on;
  }
  uint16_t readButton() override;
  uint8_t eepromRead(uint16_t addr) override { return addr < 1024 ? eeprom_[addr] : 0xFF; }
  void eepromWrite(uint16_t addr, uint8_t v) override {
    if (addr < 1024 && eeprom_[addr] != v) {
      eeprom_[addr] = v;
      eepromWrites_++;
    }
  }
  void delayMs(uint16_t ms) override { now_ += ms; }
  uint32_t millis() override { return now_; }
  void println(const char* line) override { lines_.push_back(line); }

  // Inspection for tests.
  uint16_t wiper(int pot, int w) const { return wiper_[pot][w]; }
  bool dacActive(int ch) const { return dacActive_[ch]; }
  uint16_t dacCode(int ch) const { return dacCode_[ch]; }
  bool inputsDriven() const { return driven_; }
  bool led() const { return led_; }
  // SW3: pressed from atMs for forMs; bounceMs of chatter after each edge.
  void pressButton(uint32_t atMs, uint32_t forMs, uint8_t bounceMs = 0) {
    presses_.push_back({atMs, atMs + forMs, bounceMs});
  }
  // Flip SW1/SW2 to new positions (Config sets where they start).
  void setSwitches(bool x1, bool x2) {
    changed();
    cfg_.switchX1 = x1;
    cfg_.switchX2 = x2;
  }
  void holdButtonAtPowerOn(uint32_t untilMs) { presses_.push_back({0, untilMs, 0}); }
  uint16_t buttonRawOverride = 0xFFFF;  // fixed raw reading, if set
  struct LedEdge { uint32_t ms; bool on; };
  const std::vector<LedEdge>& ledLog() const { return ledLog_; }
  // Inputs driven by the firmware, with the L LED state at that moment.
  struct Drive { bool x1, x2, led; };
  const std::vector<Drive>& drives() const { return drives_; }
  const std::vector<std::string>& lines() const { return lines_; }
  // Settled node voltages H1, H2, YP, YN for the present state.
  void solve(double v[4]) const;
  // Prediction YP - YN for the present weights and these inputs, settled
  // and noise-free, pumps at zero current (for checking training). This is
  // what the comparator and LEDs see, buffer offsets included.
  double truePrediction(bool x1, bool x2);
  uint8_t* eeprom() { return eeprom_; }
  uint32_t eepromWrites() const { return eepromWrites_; }
  uint32_t conversions() const { return conversions_; }
  // DAC code that gives zero pump current.
  double trueZeroCode() const;

 private:
  double vLow() const { return cfg_.rail * 8.2 / 41.2 * (1 + cfg_.vLowErr); }
  double vHigh() const { return cfg_.rail * 33.0 / 41.2 * (1 + cfg_.vHighErr); }
  double vMidPump() const { return cfg_.rail / 2 * (1 + cfg_.vMidPumpErr); }
  bool x1High() const;
  bool x2High() const;
  double pumpCurrent(int ch) const;
  void writePot(int pot, uint8_t addr, uint16_t value);
  void startConversion(uint16_t config);
  bool adcGone() const;
  bool timedOut();  // a failed I2C call that waited out the driver's timeout
  void changed();                 // call before any change of state
  void nodeVoltages(double v[4]);  // what the buffers show right now

  Config cfg_;
  uint16_t wiper_[8][2];
  uint16_t dacCode_[2] = {0, 0};
  bool dacActive_[2] = {false, false};
  bool driven_ = false, drivenX1_ = false, drivenX2_ = false;
  bool led_ = false;
  struct Press { uint32_t from, to; uint8_t bounce; };
  std::vector<Press> presses_;
  std::vector<LedEdge> ledLog_;
  std::vector<Drive> drives_;
  uint32_t now_ = 0;
  // ADS1115 registers.
  uint8_t adsPointer_ = 0;
  uint16_t adsConfig_ = 0x8583, adsLo_ = 0x8000, adsHi_ = 0x7FFF, adsConv_ = 0;
  uint32_t adsReadyAt_ = 0;
  // Settling: nodes move from from_ toward the solved state since tChange_.
  double from_[4] = {2.5, 2.5, 2.5, 2.5};
  double target_[4] = {2.5, 2.5, 2.5, 2.5};
  bool dirty_ = true;
  uint32_t tChange_ = 0;
  uint8_t eeprom_[1024];
  uint32_t eepromWrites_ = 0;
  uint32_t conversions_ = 0;
  std::mt19937 rng_;
  double gauss();
  double spare_ = 0;
  bool haveSpare_ = false;
  std::vector<std::string> lines_;
};

}  // namespace sim
}  // namespace eqprop
