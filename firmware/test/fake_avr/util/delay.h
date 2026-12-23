// Stand-in for <util/delay.h> in the native tests: counts the
// microseconds the code under test waits (test_twi defines it).
#pragma once
void _delay_us(double us);
