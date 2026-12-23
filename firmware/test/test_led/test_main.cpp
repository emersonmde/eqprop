// The L LED shows two states only: steady on (pass), fast flashing (fail).
#include <unity.h>

#include "blink.h"

using namespace eqprop;

void setUp() {}
void tearDown() {}

void test_pass_is_steady() {
  StatusLight s;
  s.start(true, 1000);
  for (uint32_t t = 1000; t < 5000; t += 7) TEST_ASSERT_TRUE(s.ledOn(t));
}

void test_fail_flashes_five_times_a_second() {
  StatusLight s;
  s.start(false, 1000);
  int rises = 0;
  bool last = s.ledOn(1000);
  TEST_ASSERT_TRUE(last);
  for (uint32_t t = 1001; t < 2000; t++) {
    bool on = s.ledOn(t);
    if (on && !last) rises++;
    last = on;
  }
  TEST_ASSERT_EQUAL_INT(4, rises);  // on at t0, then 4 more rises within 1 s = 5 flashes
  TEST_ASSERT_TRUE(s.ledOn(1050));
  TEST_ASSERT_FALSE(s.ledOn(1150));
}

void test_fail_survives_millis_wrap() {
  StatusLight s;
  s.start(false, 0xFFFFFF00u);
  TEST_ASSERT_TRUE(s.ledOn(0xFFFFFF00u + 50));
  TEST_ASSERT_FALSE(s.ledOn(0xFFFFFF00u + 150));
  TEST_ASSERT_TRUE(s.ledOn(0xFFFFFF00u + 250));  // past the wrap
  TEST_ASSERT_FALSE(s.ledOn(0xFFFFFF00u + 350));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_pass_is_steady);
  RUN_TEST(test_fail_flashes_five_times_a_second);
  RUN_TEST(test_fail_survives_millis_wrap);
  return UNITY_END();
}
