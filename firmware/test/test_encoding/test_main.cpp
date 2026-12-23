// Off-board tests of the SPI/I2C command words and report formatting.
// Run with: pio test -e native
#include <string.h>
#include <unity.h>

#include "drivers.h"
#include "report.h"

using namespace eqprop;

void setUp() {}
void tearDown() {}

// MCP4251 datasheet, section 7: AD3..AD0, C1 C0, D9 D8, D7..D0.
void test_mcp4251_write_wiper0() {
  TEST_ASSERT_EQUAL_HEX16(0x0080, mcp4251::writeCommand(mcp4251::kAddrWiper0, 128));
  TEST_ASSERT_EQUAL_HEX16(0x0100, mcp4251::writeCommand(mcp4251::kAddrWiper0, 256));
}
void test_mcp4251_write_wiper1() {
  TEST_ASSERT_EQUAL_HEX16(0x10FF, mcp4251::writeCommand(mcp4251::kAddrWiper1, 255));
}
void test_mcp4251_read() {
  TEST_ASSERT_EQUAL_HEX16(0x0FFF, mcp4251::readCommand(mcp4251::kAddrWiper0));
  TEST_ASSERT_EQUAL_HEX16(0x1FFF, mcp4251::readCommand(mcp4251::kAddrWiper1));
}
void test_mcp4251_response() {
  // Valid read of 0x80: CMDERR bit (bit 9) high, data in D8..D0.
  TEST_ASSERT_TRUE(mcp4251::commandValid(0xFE80));
  TEST_ASSERT_EQUAL_UINT16(0x80, mcp4251::readValue(0xFE80));
  TEST_ASSERT_FALSE(mcp4251::commandValid(0xFDFF));  // CMDERR low = error
  // A missing chip leaves MISO pulled up: looks valid but reads 0x1FF.
  TEST_ASSERT_EQUAL_UINT16(0x1FF, mcp4251::readValue(0xFFFF));
}

// MCP4822: A/B, -, GA (0 = 2x), SHDN (1 = active), D11..D0.
void test_mcp4822_words() {
  TEST_ASSERT_EQUAL_HEX16(0x19C4, mcp4822::writeCommand(0, 2500));
  TEST_ASSERT_EQUAL_HEX16(0x99C4, mcp4822::writeCommand(1, 2500));
  TEST_ASSERT_EQUAL_HEX16(0x1FFF, mcp4822::writeCommand(0, 4095));
  TEST_ASSERT_EQUAL_HEX16(0x0000, mcp4822::shutdownCommand(0));
  TEST_ASSERT_EQUAL_HEX16(0x8000, mcp4822::shutdownCommand(1));
}

// ADS1115 config: OS, MUX[2:0], PGA[2:0], MODE, DR[2:0], COMP (0x0003 = off).
void test_ads1115_config() {
  // AIN0 single-ended, +-4.096 V, single shot, 128 SPS: 0xC383.
  TEST_ASSERT_EQUAL_HEX16(0xC383, ads1115::singleShotConfig(ads1115::kAin0, ads1115::kFsr4096,
                                                            ads1115::kSps128));
  // AIN3, +-2.048 V, 860 SPS: 0xF5E3.
  TEST_ASSERT_EQUAL_HEX16(0xF5E3, ads1115::singleShotConfig(ads1115::kAin3, ads1115::kFsr2048,
                                                            ads1115::kSps860));
  // Differential AIN0-AIN1 = mux 000.
  TEST_ASSERT_EQUAL_HEX16(0x8383, ads1115::singleShotConfig(ads1115::kDiff01, ads1115::kFsr4096,
                                                            ads1115::kSps128));
}
void test_ads1115_scaling() {
  TEST_ASSERT_EQUAL_UINT32(4096000, ads1115::fullScaleMicrovolts(ads1115::kFsr4096));
  TEST_ASSERT_EQUAL_UINT32(256000, ads1115::fullScaleMicrovolts(ads1115::kFsr256));
  TEST_ASSERT_EQUAL_INT32(125, ads1115::codeToMicrovolts(1, ads1115::kFsr4096));
  TEST_ASSERT_EQUAL_INT32(2500000, ads1115::codeToMicrovolts(20000, ads1115::kFsr4096));
  TEST_ASSERT_EQUAL_INT32(-4096000, ads1115::codeToMicrovolts(-32768, ads1115::kFsr4096));
  TEST_ASSERT_EQUAL_UINT16(8, ads1115::conversionMs(ads1115::kSps128));
  TEST_ASSERT_EQUAL_UINT16(2, ads1115::conversionMs(ads1115::kSps860));
}

// The 32-bit conversions must match the 64-bit math they replaced, for
// every range, at the extremes and across random sums.
void test_ads1115_32bit_matches_64bit() {
  uint32_t seed = 12345;
  auto next = [&seed]() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
  };
  for (uint8_t p = 0; p <= ads1115::kFsr256; p++) {
    ads1115::Pga pga = static_cast<ads1115::Pga>(p);
    int64_t fs = ads1115::fullScaleMicrovolts(pga);
    for (int32_t code = -32768; code <= 32767; code += 7) {
      int64_t ref = static_cast<int64_t>(code) * fs / 32768;
      TEST_ASSERT_EQUAL_INT32(static_cast<int32_t>(ref),
                              ads1115::codeToMicrovolts(static_cast<int16_t>(code), pga));
    }
    for (int i = 0; i < 20000; i++) {
      uint8_t count = static_cast<uint8_t>(1 + next() % 255);
      int32_t sum = 0;
      if (i % 4 == 0) {
        sum = (next() & 1 ? 32767 : -32768) * count;  // extremes
      } else {
        sum = static_cast<int32_t>(next() % (65536u * count)) - 32768 * count;
      }
      int64_t num = static_cast<int64_t>(sum) * fs;
      int64_t den = static_cast<int64_t>(count) * 32768;
      int64_t ref = (num >= 0 ? num + den / 2 : num - den / 2) / den;
      TEST_ASSERT_EQUAL_INT32(static_cast<int32_t>(ref), ads1115::averageMicrovolts(sum, count, pga));
    }
  }
}

void test_line_format() {
  Line l;
  l.str("POST,").u32(3).chr(',').i32(-42).chr(',').fixed(-12345, 3).chr(',').fixed(5, 3)
      .chr(',').hex16(0x8583);
  TEST_ASSERT_EQUAL_STRING("POST,3,-42,-12.345,0.005,0x8583", l.c_str());
}
void test_line_extremes() {
  Line l;
  l.i32(INT32_MIN).chr(' ').u32(4294967295u).chr(' ').fixed(0, 0).chr(' ').fixed(-1, 3);
  TEST_ASSERT_EQUAL_STRING("-2147483648 4294967295 0 -0.001", l.c_str());
}
void test_line_never_overflows() {
  Line l;
  for (int i = 0; i < 50; i++) l.str("abcdefgh");
  TEST_ASSERT_EQUAL_UINT8(Line::kCapacity, l.length());
  TEST_ASSERT_EQUAL_size_t(Line::kCapacity, strlen(l.c_str()));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_mcp4251_write_wiper0);
  RUN_TEST(test_mcp4251_write_wiper1);
  RUN_TEST(test_mcp4251_read);
  RUN_TEST(test_mcp4251_response);
  RUN_TEST(test_mcp4822_words);
  RUN_TEST(test_ads1115_config);
  RUN_TEST(test_ads1115_scaling);
  RUN_TEST(test_ads1115_32bit_matches_64bit);
  RUN_TEST(test_line_format);
  RUN_TEST(test_line_extremes);
  RUN_TEST(test_line_never_overflows);
  return UNITY_END();
}
