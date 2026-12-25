#include "weights_store.h"

#include "progmem.h"

namespace eqprop {

uint16_t crc16(uint16_t crc, uint8_t byte) {
  crc ^= static_cast<uint16_t>(byte) << 8;
  for (uint8_t i = 0; i < 8; i++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
  return crc;
}

namespace {
uint16_t crcBytes(uint16_t crc, const void* flash, uint16_t n) {
  for (uint16_t i = 0; i < n; i++) crc = crc16(crc, charP(static_cast<const char*>(flash) + i));
  return crc;
}

// Sequential writer/reader that keeps the running CRC.
struct Cursor {
  Cursor(Hal& h, uint16_t a) : hal(h), addr(a), crc(0xFFFF) {}
  Hal& hal;
  uint16_t addr;
  uint16_t crc;
  void put8(uint8_t v) {
    hal.eepromWrite(addr++, v);
    crc = crc16(crc, v);
  }
  void put16(uint16_t v) {
    put8(v & 0xFF);
    put8(v >> 8);
  }
  uint8_t get8() {
    uint8_t v = hal.eepromRead(addr++);
    crc = crc16(crc, v);
    return v;
  }
  uint16_t get16() {
    uint16_t lo = get8();
    return lo | static_cast<uint16_t>(get8()) << 8;
  }
};
}  // namespace

uint16_t networkId(const Network& net, uint8_t f) {
  uint16_t c = 0xFFFF;
  c = crc16(c, net.nInputs);
  c = crc16(c, net.nSources);
  c = crc16(c, net.nNodes);
  c = crc16(c, net.nWeights);
  c = crc16(c, net.nPumps);
  c = crc16(c, net.nSamples);
  c = crcBytes(c, net.sources, sizeof(Source) * net.nSources);
  c = crcBytes(c, net.nodes, sizeof(NetNode) * net.nNodes);
  c = crcBytes(c, net.weights, sizeof(NetWeight) * net.nWeights);
  c = crcBytes(c, net.pumps, sizeof(Pump) * net.nPumps);
  c = crcBytes(c, net.samples + f * net.nSamples, sizeof(Sample) * net.nSamples);
  return c;
}

uint16_t WeightStore::size() const { return 2 + 1 + 1 + 2 + 2 * net_.nWeights + 2 + 1 + 2 + 4 * net_.nPumps + 2; }

void WeightStore::save(const uint16_t* taps, const Calibration& cal, uint8_t f) {
  Cursor c(hal_, store::kBase);
  c.put8('E');
  c.put8('Q');
  c.put8(store::kVersion);
  c.put8(net_.nWeights);
  c.put16(networkId(net_, f));
  for (uint8_t k = 0; k < net_.nWeights; k++) c.put16(taps[k]);
  c.put16(cal.settleMs);
  c.put8(cal.navg);
  c.put16(cal.nudgeNa);
  for (uint8_t p = 0; p < net_.nPumps; p++) c.put16(cal.dacZero[p]);
  for (uint8_t p = 0; p < net_.nPumps; p++) c.put16(cal.codesPerUa[p]);
  uint16_t crc = c.crc;
  c.put16(crc);
}

void WeightStore::clear() { hal_.eepromWrite(store::kBase, 0); }

store::Status WeightStore::load(uint16_t* taps, Calibration& cal, uint8_t& f) {
  bool blank = true;
  for (uint16_t i = 0; i < size(); i++) {
    if (hal_.eepromRead(store::kBase + i) != 0xFF) {
      blank = false;
      break;
    }
  }
  if (blank) return store::kBlank;
  Cursor c(hal_, store::kBase);
  if (c.get8() != 'E' || c.get8() != 'Q') return store::kBadMarker;
  if (c.get8() != store::kVersion) return store::kBadVersion;
  if (c.get8() != net_.nWeights) return store::kOtherNetwork;
  // The ID says which function the weights are for.
  uint16_t id = c.get16();
  uint8_t fn = 0;
  while (id != networkId(net_, fn)) {
    if (++fn >= net_.nFunctions) return store::kOtherNetwork;
  }
  uint16_t t[kMaxNetWeights];
  for (uint8_t k = 0; k < net_.nWeights; k++) t[k] = c.get16();
  Calibration got = cal;
  got.settleMs = c.get16();
  got.navg = c.get8();
  got.nudgeNa = c.get16();
  for (uint8_t p = 0; p < net_.nPumps; p++) got.dacZero[p] = c.get16();
  for (uint8_t p = 0; p < net_.nPumps; p++) got.codesPerUa[p] = c.get16();
  uint16_t want = c.crc;
  if (c.get16() != want) return store::kBadCrc;
  for (uint8_t k = 0; k < net_.nWeights; k++) {
    if (t[k] > net_.maxTap) return store::kBadValue;
  }
  if (got.navg == 0 || got.settleMs == 0 || got.nudgeNa == 0) return store::kBadValue;
  for (uint8_t p = 0; p < net_.nPumps; p++) {
    if (got.dacZero[p] > 4095 || got.codesPerUa[p] == 0) return store::kBadValue;
  }
  for (uint8_t k = 0; k < net_.nWeights; k++) taps[k] = t[k];
  cal = got;
  f = fn;
  return store::kOk;
}

}  // namespace eqprop
