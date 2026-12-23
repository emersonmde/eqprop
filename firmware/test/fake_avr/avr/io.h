// Stand-in for <avr/io.h> in the native tests: just the TWI registers and
// bits that src/twi_master.cpp uses, backed by a small bus model
// (test_twi). Writing TWCR runs the model, as the real unit acts on a
// TWCR write.
#pragma once
#include <stdint.h>

#ifndef F_CPU
#define F_CPU 16000000UL
#endif
#define _BV(b) (1u << (b))
#define TWINT 7
#define TWEA 6
#define TWSTA 5
#define TWSTO 4
#define TWEN 2
#define PC4 4
#define PC5 5

namespace fake_avr {
struct Twcr {
  uint8_t v = 0;
  Twcr& operator=(unsigned x);
  operator uint8_t() const { return v; }
};
}  // namespace fake_avr

extern fake_avr::Twcr TWCR;
extern uint8_t TWSR, TWDR, TWBR, DDRC, PORTC;
