// A small polled I2C master for the ATmega328P's TWI unit, used in place
// of the Arduino Wire library. The firmware only ever talks to one chip
// (the ADS1115) with short blocking writes and reads, and Wire's
// interrupt-driven master/slave code and five 32-byte buffers cost about
// 2.3 KB of flash and 160 bytes of RAM on the Nano for that.
//
// Every wait has a timeout, so a missing chip, a stuck bus or a short on
// SDA/SCL makes the call return false instead of hanging; after a
// timeout the TWI unit is reset (as Wire does with setWireTimeout(..., true)).
#pragma once
#include <stdint.h>

namespace twi {

// Enables the internal pull-ups on SDA/SCL (as Wire.begin() does) and the
// TWI unit at about `hz` (100 kHz to 400 kHz at 16 MHz).
void begin(uint32_t hz);

// START, address + write, `len` bytes, STOP. False if any part is not
// acknowledged or times out.
bool write(uint8_t addr7, const uint8_t* data, uint8_t len);

// START, address + read, `len` bytes (ACK on all but the last), STOP.
bool read(uint8_t addr7, uint8_t* data, uint8_t len);

// How long any single bus step may take before the call gives up.
constexpr uint16_t kTimeoutUs = 3000;

}  // namespace twi
