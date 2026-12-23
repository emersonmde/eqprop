// Thin drivers for the board's three chip types. Command formats are from
// the Microchip and TI datasheets:
//   MCP4251 (DS22060): 16-bit command = AD3..AD0, C1 C0, D9 D8, D7..D0.
//     C = 00 write, 11 read. Wiper 0 at address 0, wiper 1 at address 1,
//     TCON at 4. During a read, SDO gives CMDERR on the 7th clock
//     (1 = valid command) and D8..D0 on the last 9. Taps 0..256.
//   MCP4822 (DS20002249): bit 15 A/B (0 = A), bit 13 GA (0 = 2x),
//     bit 12 SHDN (1 = active), bits 11..0 data. Needs exactly one
//     16-clock frame per write. No readback.
//   ADS1115 (SBAS444): pointer 0 conversion, 1 config, 2 Lo_thresh
//     (reset 0x8000), 3 Hi_thresh (reset 0x7FFF). Config: OS[15]
//     MUX[14:12] PGA[11:9] MODE[8] DR[7:5] COMP[4:0].
#pragma once
#include <stdint.h>

#include "hal.h"
#include "network.h"

namespace eqprop {

// ---------------- MCP4251 dual digital pot ----------------
namespace mcp4251 {
constexpr uint16_t kMaxTap = 256;
constexpr uint8_t kAddrWiper0 = 0x0;
constexpr uint8_t kAddrWiper1 = 0x1;
constexpr uint8_t kAddrTcon = 0x4;
constexpr uint8_t kAddrStatus = 0x5;

constexpr uint16_t writeCommand(uint8_t addr, uint16_t value) {
  return static_cast<uint16_t>(((addr & 0x0F) << 12) | (0u << 10) | (value & 0x01FF));
}
constexpr uint16_t readCommand(uint8_t addr) {
  return static_cast<uint16_t>(((addr & 0x0F) << 12) | (3u << 10) | 0x03FF);
}
// Bit 9 of the 16 bits read back is CMDERR: 1 means the command was valid.
constexpr bool commandValid(uint16_t response) { return (response & 0x0200) != 0; }
constexpr uint16_t readValue(uint16_t response) { return response & 0x01FF; }
}  // namespace mcp4251

class Pots {
 public:
  explicit Pots(Hal& hal) : hal_(hal) {}
  // Write a tap (0..256) to one wiper of one pot (pot = 0..7, wiper 0/1).
  // Returns false if the chip flagged the command as invalid.
  bool write(uint8_t pot, uint8_t wiper, uint16_t tap);
  // Read a wiper back. Returns false if the chip flagged the command
  // as invalid (also what a missing chip with MISO pulled up looks like,
  // except that bit 9 reads 1; the self-test compares values to catch that).
  bool read(uint8_t pot, uint8_t wiper, uint16_t& tap);
  // Set every wiper of every pot to the same tap.
  void writeAll(uint16_t tap);
  // Set all 16 weights; taps[k] is W(k+1).
  // Write taps[k] to weight k of `net` (its pot and wiper).
  void writeWeights(const Network& net, const uint16_t* taps);

 private:
  Hal& hal_;
};

// ---------------- MCP4822 dual DAC ----------------
namespace mcp4822 {
constexpr uint16_t kMaxCode = 4095;
// 2x gain (GA = 0), active (SHDN = 1).
constexpr uint16_t writeCommand(uint8_t channel, uint16_t code) {
  return static_cast<uint16_t>(((channel & 1u) << 15) | (0u << 13) | (1u << 12) | (code & 0x0FFF));
}
// Shut the channel down (output 500k to ground).
constexpr uint16_t shutdownCommand(uint8_t channel) {
  return static_cast<uint16_t>(((channel & 1u) << 15) | (0u << 13) | (0u << 12));
}
}  // namespace mcp4822

class Dac {
 public:
  explicit Dac(Hal& hal) : hal_(hal) {}
  // code is clamped to 0..4095. 1 mV per code at 2x gain (nominal).
  void write(uint8_t channel, uint16_t code);

 private:
  Hal& hal_;
};

// ---------------- ADS1115 16-bit ADC ----------------
namespace ads1115 {
constexpr uint8_t kRegConversion = 0;
constexpr uint8_t kRegConfig = 1;
constexpr uint8_t kRegLoThresh = 2;
constexpr uint8_t kRegHiThresh = 3;
constexpr uint16_t kLoThreshReset = 0x8000;
constexpr uint16_t kHiThreshReset = 0x7FFF;

enum Mux : uint8_t {
  kDiff01 = 0,  // AIN0 - AIN1  (H1 - H2)
  kDiff03 = 1,  // AIN0 - AIN3  (H1 - YN)
  kDiff13 = 2,  // AIN1 - AIN3  (H2 - YN)
  kDiff23 = 3,  // AIN2 - AIN3  (YP - YN)
  kAin0 = 4,    // H1
  kAin1 = 5,    // H2
  kAin2 = 6,    // YP
  kAin3 = 7,    // YN
};
enum Pga : uint8_t {
  kFsr6144 = 0,
  kFsr4096 = 1,
  kFsr2048 = 2,
  kFsr1024 = 3,
  kFsr512 = 4,
  kFsr256 = 5,
};
enum Rate : uint8_t {
  kSps8 = 0, kSps16 = 1, kSps32 = 2, kSps64 = 3,
  kSps128 = 4, kSps250 = 5, kSps475 = 6, kSps860 = 7,
};

// Single-shot conversion request, comparator disabled.
constexpr uint16_t singleShotConfig(Mux mux, Pga pga, Rate rate) {
  return static_cast<uint16_t>((1u << 15) | ((mux & 7u) << 12) | ((pga & 7u) << 9) | (1u << 8) |
                               ((rate & 7u) << 5) | 0x0003);
}
// Full-scale range in microvolts.
uint32_t fullScaleMicrovolts(Pga pga);
// Signed conversion code to microvolts (one LSB = FSR / 32768).
int32_t codeToMicrovolts(int16_t code, Pga pga);
// Mean of count readings whose codes sum to sum, in uV, rounded to the
// nearest microvolt (halves away from zero).
int32_t averageMicrovolts(int32_t sum, uint8_t count, Pga pga);
// Nominal conversion time in milliseconds, rounded up.
uint16_t conversionMs(Rate rate);
}  // namespace ads1115

class Adc {
 public:
  explicit Adc(Hal& hal) : hal_(hal) {}
  bool readRegister(uint8_t reg, uint16_t& value);
  bool writeRegister(uint8_t reg, uint16_t value);
  // Start one conversion, wait for it, return the signed code.
  // False on no acknowledge or if the conversion never finished.
  bool convert(ads1115::Mux mux, ads1115::Pga pga, ads1115::Rate rate, int16_t& code);
  // Average `count` conversions and return microvolts.
  bool readMicrovolts(ads1115::Mux mux, ads1115::Pga pga, ads1115::Rate rate, uint8_t count,
                      int32_t& microvolts);

 private:
  Hal& hal_;
};

}  // namespace eqprop
