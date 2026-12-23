// EEPROM image of trained weights: round trip, and refusal of blank,
// corrupt, old-version or other-layout images.
#include <unity.h>

#include "board_map.h"
#include "sim_board.h"
#include "weights_store.h"

using namespace eqprop;
using sim::Board;
using sim::Config;

void setUp() {}
void tearDown() {}

namespace {
Network net() { return loadP(&kBoardNetwork); }

void fill(uint16_t* taps, Calibration& cal) {
  for (uint8_t k = 0; k < 16; k++) taps[k] = static_cast<uint16_t>(k * 17);
  taps[15] = 256;
  cal.settleMs = 37;
  cal.navg = 9;
  cal.nudgeNa = 2000;
  cal.dacZero[0] = 2471;
  cal.dacZero[1] = 2533;
  cal.codesPerUa[0] = 612;
  cal.codesPerUa[1] = 433;
}
}  // namespace

void test_round_trip() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal);
  uint16_t got[16] = {0};
  Calibration back;
  TEST_ASSERT_EQUAL_UINT8(store::kOk, st.load(got, back));
  TEST_ASSERT_EQUAL_UINT16_ARRAY(taps, got, 16);
  TEST_ASSERT_EQUAL_UINT16(37, back.settleMs);
  TEST_ASSERT_EQUAL_UINT8(9, back.navg);
  TEST_ASSERT_EQUAL_UINT16(2000, back.nudgeNa);
  TEST_ASSERT_EQUAL_UINT16(2471, back.dacZero[0]);
  TEST_ASSERT_EQUAL_UINT16(2533, back.dacZero[1]);
  TEST_ASSERT_EQUAL_UINT16(612, back.codesPerUa[0]);
  TEST_ASSERT_EQUAL_UINT16(433, back.codesPerUa[1]);
  TEST_ASSERT_EQUAL_UINT16(53, st.size());
}

void test_blank_eeprom_refused() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t got[16];
  Calibration cal;
  TEST_ASSERT_EQUAL_UINT8(store::kBlank, st.load(got, cal));
}

// Any single corrupted byte is caught, and nothing is copied out.
void test_corrupt_image_refused() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  for (uint16_t at = 0; at < st.size(); at++) {
    st.save(taps, cal);
    b.eepromWrite(at, b.eepromRead(at) ^ 0x10);
    uint16_t got[16];
    for (uint16_t& g : got) g = 0xBEEF;
    Calibration back;
    store::Status s = st.load(got, back);
    TEST_ASSERT_NOT_EQUAL(store::kOk, s);
    TEST_ASSERT_EQUAL_UINT16(0xBEEF, got[0]);
    TEST_ASSERT_EQUAL_UINT16(5, back.settleMs);  // default kept
  }
}

void test_wrong_version_refused() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal);
  b.eepromWrite(2, store::kVersion + 1);
  TEST_ASSERT_EQUAL_UINT8(store::kBadVersion, st.load(taps, cal));
}

// A changed board map (here one weight joined to other nodes) gets a new
// network id, so weights trained on the old layout are not loaded.
void test_other_network_refused() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal);
  NetWeight changed[16];
  for (uint8_t k = 0; k < 16; k++) changed[k] = n.weights[k];
  changed[3].b = changed[3].b == 6 ? 7 : 6;
  Network other = n;
  other.weights = changed;
  TEST_ASSERT_NOT_EQUAL(networkId(n), networkId(other));
  WeightStore st2(b, other);
  TEST_ASSERT_EQUAL_UINT8(store::kOtherNetwork, st2.load(taps, cal));
}

// A tap past the end of the pot is refused even with a matching CRC.
void test_out_of_range_tap_refused() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  taps[4] = 300;
  st.save(taps, cal);
  TEST_ASSERT_EQUAL_UINT8(store::kBadValue, st.load(taps, cal));
}

// Saving the same image twice writes nothing the second time.
void test_resave_writes_nothing() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal);
  uint32_t before = b.eepromWrites();
  st.save(taps, cal);
  TEST_ASSERT_EQUAL_UINT32(before, b.eepromWrites());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_round_trip);
  RUN_TEST(test_blank_eeprom_refused);
  RUN_TEST(test_corrupt_image_refused);
  RUN_TEST(test_wrong_version_refused);
  RUN_TEST(test_other_network_refused);
  RUN_TEST(test_out_of_range_tap_refused);
  RUN_TEST(test_resave_writes_nothing);
  return UNITY_END();
}
