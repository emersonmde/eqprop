// Trained weights and calibration kept in the Nano's EEPROM, so the board
// can come back up already trained.
//
// Layout from address 0:
//   'E' 'Q'  version  nWeights  networkId(2)  taps(2 x n)
//   settleMs(2) navg nudgeNa(2) dacZero(2 x pumps) codesPerUa(2 x pumps)
//   CRC-16/CCITT over everything before it (2)
// The image is refused if the marker, version, network id (a CRC of the
// board map's tables, so a different layout never loads old weights), a
// tap range or the CRC doesn't match. Blank EEPROM (all 0xFF) is refused.
// The network id also covers the trained function's samples, so it says
// which function the weights are for.
#pragma once
#include <stdint.h>

#include "hal.h"
#include "network.h"
#include "trainer.h"

namespace eqprop {

namespace store {
constexpr uint8_t kVersion = 1;
constexpr uint16_t kBase = 0;
enum Status : uint8_t { kOk = 0, kBlank, kBadMarker, kBadVersion, kOtherNetwork, kBadCrc, kBadValue };
}  // namespace store

uint16_t crc16(uint16_t crc, uint8_t byte);
// CRC of the network's tables with function f's samples: changes whenever
// the board map changes, and differs between functions. For XOR (f = 0) it
// is the ID firmware 0.4.0 and 0.5.0 stored, so their weights still load.
uint16_t networkId(const Network& net, uint8_t f = 0);

class WeightStore {
 public:
  WeightStore(Hal& hal, const Network& net) : hal_(hal), net_(net) {}
  // Writes only bytes that differ (EEPROM wear).
  // f: the function the weights were trained for.
  void save(const uint16_t* taps, const Calibration& cal, uint8_t f);
  // Fills in all three only when it returns kOk.
  store::Status load(uint16_t* taps, Calibration& cal, uint8_t& f);
  // Make the saved image invalid (one byte: the marker), so nothing loads
  // until the next save. load() then reports kBadMarker.
  void clear();
  // Number of bytes an image takes.
  uint16_t size() const;

 private:
  Hal& hal_;
  const Network& net_;
};

}  // namespace eqprop
