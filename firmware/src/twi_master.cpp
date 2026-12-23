#ifndef EQPROP_USE_WIRE  // the Wire build does not use this driver
#include "twi_master.h"

#include <avr/io.h>
#include <util/delay.h>

namespace twi {
namespace {

// TWSR status codes (ATmega328P datasheet, tables 22-2 and 22-3).
constexpr uint8_t kStart = 0x08;
constexpr uint8_t kRepeatedStart = 0x10;
constexpr uint8_t kAddrWriteAck = 0x18;
constexpr uint8_t kDataWriteAck = 0x28;
constexpr uint8_t kAddrReadAck = 0x40;
constexpr uint8_t kDataReadAck = 0x50;
constexpr uint8_t kDataReadNack = 0x58;

uint8_t status() { return TWSR & 0xF8; }

// An address or data byte we sent was acknowledged. Like Wire's interrupt
// handler, take either "acked" code at either point; a real chip only
// gives the matching one, and simavr 1.6 reports 0x28 after SLA+W.
bool sentAcked(uint8_t s) { return s == kAddrWriteAck || s == kDataWriteAck; }

void reset() {
  // Same recovery as Wire's timeout reset: turn the unit off and on,
  // which releases SDA and SCL.
  TWCR = 0;
  TWCR = _BV(TWEN);
}

// Start an action (TWINT written as 1 clears it) and wait for it to end.
bool step(uint8_t twcr) {
  TWCR = twcr | _BV(TWINT) | _BV(TWEN);
  for (uint16_t us = 0; !(TWCR & _BV(TWINT)); us++) {
    if (us >= kTimeoutUs) {
      reset();
      return false;
    }
    _delay_us(1);
  }
  return true;
}

void stop() {
  TWCR = _BV(TWINT) | _BV(TWEN) | _BV(TWSTO);
  // TWSTO clears once the STOP is on the bus (no TWINT for a STOP).
  for (uint16_t us = 0; TWCR & _BV(TWSTO); us++) {
    if (us >= kTimeoutUs) {
      reset();
      return;
    }
    _delay_us(1);
  }
}

// START and address. On failure the bus is already released.
bool open(uint8_t sla) {
  if (!step(_BV(TWSTA))) return false;
  uint8_t s = status();
  if (s != kStart && s != kRepeatedStart) {
    stop();
    return false;
  }
  TWDR = sla;
  if (!step(0)) return false;
  bool acked = (sla & 1) ? status() == kAddrReadAck : sentAcked(status());
  if (!acked) {
    stop();
    return false;
  }
  return true;
}

}  // namespace

void begin(uint32_t hz) {
  // Internal pull-ups on SDA (PC4, A4) and SCL (PC5, A5), as Wire does;
  // the board's own pull-ups set the real rise time.
  DDRC &= static_cast<uint8_t>(~(_BV(PC4) | _BV(PC5)));
  PORTC |= _BV(PC4) | _BV(PC5);
  TWSR = 0;  // prescaler 1
  TWBR = static_cast<uint8_t>(((F_CPU / hz) - 16) / 2);
  TWCR = _BV(TWEN);
}

bool write(uint8_t addr7, const uint8_t* data, uint8_t len) {
  if (!open(static_cast<uint8_t>(addr7 << 1))) return false;
  for (uint8_t i = 0; i < len; i++) {
    TWDR = data[i];
    if (!step(0)) return false;
    if (!sentAcked(status())) {
      stop();
      return false;
    }
  }
  stop();
  return true;
}

bool read(uint8_t addr7, uint8_t* data, uint8_t len) {
  if (len == 0) return false;
  if (!open(static_cast<uint8_t>((addr7 << 1) | 1))) return false;
  for (uint8_t i = 0; i < len; i++) {
    bool last = i + 1 == len;
    if (!step(last ? 0 : _BV(TWEA))) return false;
    if (status() != (last ? kDataReadNack : kDataReadAck)) {
      stop();
      return false;
    }
    data[i] = TWDR;
  }
  stop();
  return true;
}

}  // namespace twi

#endif  // EQPROP_USE_WIRE
