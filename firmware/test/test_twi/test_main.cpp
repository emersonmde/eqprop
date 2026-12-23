// The polled I2C driver (src/twi_master.cpp) built against a fake TWI unit
// (test/fake_avr): every wait gives up after its timeout and resets the
// unit, so a stuck bus or a chip that stops mid-transfer can't hang the
// firmware. The happy path is also checked here; simavr runs the real
// AVR build against a simulated ADS1115 (test_avr/twi_master).
#include <stdint.h>

#include <avr/io.h>
#include <unity.h>

#include "../../src/twi_master.cpp"

// ---------------- fake TWI unit ----------------
fake_avr::Twcr TWCR;
uint8_t TWSR, TWDR, TWBR, DDRC, PORTC;

namespace {
struct Bus {
  bool stuck = false;        // SCL held low: no action ever completes
  bool stopStuck = false;    // the STOP never gets onto the bus
  int hangAfter = -1;        // actions that complete before the bus sticks
  uint8_t device = 0x48;     // 7-bit address that acknowledges
  uint8_t readByte = 0xA5;   // what the device sends
  int actions = 0;
  int resets = 0;
  bool started = false, addressed = false, reading = false;
  uint32_t us = 0;           // time spent in _delay_us
} bus;

void complete(uint8_t status) {
  TWSR = status;
  TWCR.v |= _BV(TWINT);
}
}  // namespace

void _delay_us(double d) { bus.us += static_cast<uint32_t>(d); }

fake_avr::Twcr& fake_avr::Twcr::operator=(unsigned x) {
  uint8_t w = static_cast<uint8_t>(x);
  if (w == 0) {  // unit off: what reset() does first
    v = 0;
    bus.resets++;
    bus.started = bus.addressed = false;
    return *this;
  }
  bool go = w & _BV(TWINT);
  v = static_cast<uint8_t>(w & ~_BV(TWINT));  // writing 1 clears TWINT
  if (!go || !(w & _BV(TWEN))) return *this;
  if (w & _BV(TWSTO)) {  // STOP: TWSTO clears once it is on the bus
    bus.started = bus.addressed = false;
    if (!bus.stopStuck && !bus.stuck) v &= static_cast<uint8_t>(~_BV(TWSTO));
    return *this;
  }
  if (bus.stuck || (bus.hangAfter >= 0 && bus.actions >= bus.hangAfter)) return *this;
  bus.actions++;
  if (w & _BV(TWSTA)) {
    complete(bus.started ? 0x10 : 0x08);
    bus.started = true;
    bus.addressed = false;
  } else if (!bus.addressed) {
    bus.addressed = true;
    bus.reading = TWDR & 1;
    bool ack = (TWDR >> 1) == bus.device;
    complete(bus.reading ? (ack ? 0x40 : 0x48) : (ack ? 0x18 : 0x20));
  } else if (bus.reading) {
    TWDR = bus.readByte;
    complete((w & _BV(TWEA)) ? 0x50 : 0x58);
  } else {
    complete(0x28);
  }
  return *this;
}

void setUp() {
  bus = Bus();
  TWCR.v = 0;
  twi::begin(400000);
}
void tearDown() {}

// One call may wait out at most a few step timeouts (step, then STOP).
void assertTimedOut(bool ok) {
  TEST_ASSERT_FALSE(ok);
  TEST_ASSERT_TRUE(bus.us >= twi::kTimeoutUs);
  TEST_ASSERT_TRUE(bus.us <= 2u * twi::kTimeoutUs + 10u);
  TEST_ASSERT_TRUE(bus.resets >= 1);
  TEST_ASSERT_EQUAL_HEX8(_BV(TWEN), TWCR.v);  // unit back on, idle
}

void test_begin_sets_400khz_and_pullups() {
  TEST_ASSERT_EQUAL_UINT8(12, TWBR);  // (16 MHz / 400 kHz - 16) / 2
  TEST_ASSERT_EQUAL_HEX8(0x30, PORTC & 0x30);
}

void test_write_and_read_ok() {
  uint8_t out[3] = {1, 2, 3}, in[2] = {0, 0};
  TEST_ASSERT_TRUE(twi::write(0x48, out, 3));
  TEST_ASSERT_TRUE(twi::read(0x48, in, 2));
  TEST_ASSERT_EQUAL_HEX8(0xA5, in[0]);
  TEST_ASSERT_EQUAL_HEX8(0xA5, in[1]);
  TEST_ASSERT_EQUAL_UINT32(0, bus.us);  // nothing had to wait here
}

void test_missing_chip_nack_returns_false_fast() {
  uint8_t b = 0;
  bus.device = 0x49;
  TEST_ASSERT_FALSE(twi::write(0x48, &b, 1));
  TEST_ASSERT_FALSE(twi::read(0x48, &b, 1));
  TEST_ASSERT_EQUAL_UINT32(0, bus.us);
  TEST_ASSERT_EQUAL_INT(0, bus.resets);
}

void test_stuck_bus_start_times_out() {
  uint8_t b = 0;
  bus.stuck = true;
  assertTimedOut(twi::write(0x48, &b, 1));
  bus.us = 0;
  assertTimedOut(twi::read(0x48, &b, 1));
}

void test_chip_stops_mid_write_times_out() {
  uint8_t out[3] = {1, 2, 3};
  bus.hangAfter = 3;  // START, address, first byte; the second never ends
  assertTimedOut(twi::write(0x48, out, 3));
}

void test_chip_stops_mid_read_times_out() {
  uint8_t in[2] = {0, 0};
  bus.hangAfter = 2;  // START and address acked, then the data never comes
  assertTimedOut(twi::read(0x48, in, 2));
}

void test_stop_that_never_finishes_times_out() {
  uint8_t out[1] = {1};
  bus.stopStuck = true;
  twi::write(0x48, out, 1);  // the data went through; the STOP did not
  TEST_ASSERT_TRUE(bus.us >= twi::kTimeoutUs && bus.us <= twi::kTimeoutUs + 10u);
  TEST_ASSERT_EQUAL_HEX8(_BV(TWEN), TWCR.v);
}

void test_recovers_after_timeout() {
  uint8_t in[2] = {0, 0};
  bus.stuck = true;
  TEST_ASSERT_FALSE(twi::read(0x48, in, 2));
  bus.stuck = false;
  TEST_ASSERT_TRUE(twi::read(0x48, in, 2));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_begin_sets_400khz_and_pullups);
  RUN_TEST(test_write_and_read_ok);
  RUN_TEST(test_missing_chip_nack_returns_false_fast);
  RUN_TEST(test_stuck_bus_start_times_out);
  RUN_TEST(test_chip_stops_mid_write_times_out);
  RUN_TEST(test_chip_stops_mid_read_times_out);
  RUN_TEST(test_stop_that_never_finishes_times_out);
  RUN_TEST(test_recovers_after_timeout);
  return UNITY_END();
}
