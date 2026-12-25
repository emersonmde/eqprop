// EEPROM image of trained weights: round trip, and refusal of blank,
// corrupt, old-version or other-layout images. The image also says which
// function the weights are for, and images from before that still load.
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
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal, 0);
  uint16_t got[16] = {0};
  Calibration back;
  TEST_ASSERT_EQUAL_UINT8(store::kOk, st.load(got, back, f));
  TEST_ASSERT_EQUAL_UINT16_ARRAY(taps, got, 16);
  TEST_ASSERT_EQUAL_UINT16(37, back.settleMs);
  TEST_ASSERT_EQUAL_UINT8(9, back.navg);
  TEST_ASSERT_EQUAL_UINT16(2000, back.nudgeNa);
  TEST_ASSERT_EQUAL_UINT16(2471, back.dacZero[0]);
  TEST_ASSERT_EQUAL_UINT16(2533, back.dacZero[1]);
  TEST_ASSERT_EQUAL_UINT16(612, back.codesPerUa[0]);
  TEST_ASSERT_EQUAL_UINT16(433, back.codesPerUa[1]);
  TEST_ASSERT_EQUAL_UINT16(53, st.size());
  TEST_ASSERT_EQUAL_UINT8(0, f);
}

void test_blank_eeprom_refused() {
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t got[16];
  Calibration cal;
  TEST_ASSERT_EQUAL_UINT8(store::kBlank, st.load(got, cal, f));
}

// Any single corrupted byte is caught, and nothing is copied out.
void test_corrupt_image_refused() {
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  for (uint16_t at = 0; at < st.size(); at++) {
    st.save(taps, cal, 0);
    b.eepromWrite(at, b.eepromRead(at) ^ 0x10);
    uint16_t got[16];
    for (uint16_t& g : got) g = 0xBEEF;
    Calibration back;
    store::Status s = st.load(got, back, f);
    TEST_ASSERT_NOT_EQUAL(store::kOk, s);
    TEST_ASSERT_EQUAL_UINT16(0xBEEF, got[0]);
    TEST_ASSERT_EQUAL_UINT16(5, back.settleMs);  // default kept
    TEST_ASSERT_EQUAL_UINT8(0xEE, f);
  }
}

void test_wrong_version_refused() {
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal, 0);
  b.eepromWrite(2, store::kVersion + 1);
  TEST_ASSERT_EQUAL_UINT8(store::kBadVersion, st.load(taps, cal, f));
}

// A changed board map (here one weight joined to other nodes) gets a new
// network id, so weights trained on the old layout are not loaded.
void test_other_network_refused() {
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal, 0);
  NetWeight changed[16];
  for (uint8_t k = 0; k < 16; k++) changed[k] = n.weights[k];
  changed[3].b = changed[3].b == 6 ? 7 : 6;
  Network other = n;
  other.weights = changed;
  TEST_ASSERT_NOT_EQUAL(networkId(n), networkId(other));
  WeightStore st2(b, other);
  TEST_ASSERT_EQUAL_UINT8(store::kOtherNetwork, st2.load(taps, cal, f));
}

// A tap past the end of the pot is refused even with a matching CRC.
void test_out_of_range_tap_refused() {
  uint8_t f = 0xEE;
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  taps[4] = 300;
  st.save(taps, cal, 0);
  TEST_ASSERT_EQUAL_UINT8(store::kBadValue, st.load(taps, cal, f));
}

// Saving the same image twice writes nothing the second time.
void test_resave_writes_nothing() {
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  uint16_t taps[16];
  Calibration cal;
  fill(taps, cal);
  st.save(taps, cal, 0);
  uint32_t before = b.eepromWrites();
  st.save(taps, cal, 0);
  TEST_ASSERT_EQUAL_UINT32(before, b.eepromWrites());
}

// Each function's weights come back as that function's, whichever was
// saved last, and no two functions share an ID.
void test_round_trip_per_function() {
  Network n = net();
  TEST_ASSERT_EQUAL_UINT8(4, n.nFunctions);
  for (uint8_t want = 0; want < n.nFunctions; want++) {
    Board b{Config()};
    WeightStore st(b, n);
    uint16_t taps[16];
    Calibration cal;
    fill(taps, cal);
    st.save(taps, cal, (want + 1) % n.nFunctions);  // something else was there
    taps[3] = 200 + want;
    st.save(taps, cal, want);
    uint16_t got[16] = {0};
    Calibration back;
    uint8_t f = 0xEE;
    TEST_ASSERT_EQUAL_UINT8(store::kOk, st.load(got, back, f));
    TEST_ASSERT_EQUAL_UINT8(want, f);
    TEST_ASSERT_EQUAL_UINT16_ARRAY(taps, got, 16);
    for (uint8_t g = 0; g < want; g++) TEST_ASSERT_NOT_EQUAL(networkId(n, g), networkId(n, want));
  }
}

// The 53 bytes firmware 0.4.0 and 0.5.0 (which only knew XOR) wrote for the
// values in fill(). They load as XOR, and saving XOR still writes the same.
void test_image_from_before_the_picker_loads_as_xor() {
  const uint8_t kOld[53] = {
      0x45, 0x51, 0x01, 0x10, 0xA6, 0x0B, 0x00, 0x00, 0x11, 0x00, 0x22, 0x00, 0x33, 0x00,
      0x44, 0x00, 0x55, 0x00, 0x66, 0x00, 0x77, 0x00, 0x88, 0x00, 0x99, 0x00, 0xAA, 0x00,
      0xBB, 0x00, 0xCC, 0x00, 0xDD, 0x00, 0xEE, 0x00, 0x00, 0x01, 0x25, 0x00, 0x09, 0xD0,
      0x07, 0xA7, 0x09, 0xE5, 0x09, 0x64, 0x02, 0xB1, 0x01, 0x43, 0x25};
  Board b{Config()};
  Network n = net();
  WeightStore st(b, n);
  for (uint16_t i = 0; i < sizeof kOld; i++) b.eepromWrite(i, kOld[i]);
  uint16_t taps[16], got[16] = {0};
  Calibration cal, back;
  fill(taps, cal);
  uint8_t f = 0xEE;
  TEST_ASSERT_EQUAL_UINT8(store::kOk, st.load(got, back, f));
  TEST_ASSERT_EQUAL_UINT8(0, f);
  TEST_ASSERT_EQUAL_STRING("XOR", kFunctionName[f]);
  TEST_ASSERT_EQUAL_UINT16_ARRAY(taps, got, 16);
  TEST_ASSERT_EQUAL_UINT16(cal.settleMs, back.settleMs);
  Board b2{Config()};
  WeightStore(b2, n).save(taps, cal, 0);
  for (uint16_t i = 0; i < sizeof kOld; i++) TEST_ASSERT_EQUAL_HEX8(kOld[i], b2.eepromRead(i));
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
  RUN_TEST(test_round_trip_per_function);
  RUN_TEST(test_image_from_before_the_picker_loads_as_xor);
  return UNITY_END();
}
