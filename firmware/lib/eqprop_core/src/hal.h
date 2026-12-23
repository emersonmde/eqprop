// Hardware access used by the drivers and the self-test.
//
// The Nano build implements this in src/hal_arduino.cpp. The native tests
// implement it with a simulated board (lib/eqprop_sim), so every driver
// and the whole self-test run on a Mac without hardware.
#pragma once
#include <stdint.h>

namespace eqprop {

class Hal {
 public:

  // One 16-bit SPI transfer (mode 0,0, MSB first) with device `dev`
  // (see Device in board_map.h) selected. Returns the 16 bits read on MISO.
  virtual uint16_t spi16(uint8_t dev, uint16_t word) = 0;

  // I2C. Return false if the device did not acknowledge or timed out.
  virtual bool i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) = 0;
  virtual bool i2cRead(uint8_t addr, uint8_t* data, uint8_t len) = 0;

  // Drive MUX_A / MUX_B (true = V_HIGH, logic 1), overriding SW1/SW2.
  virtual void driveInputs(bool x1High, bool x2High) = 0;
  // Stop driving MUX_A / MUX_B so the switches choose the inputs again.
  virtual void releaseInputs() = 0;
  // 10-bit reading of X1 (which = 0, pin A0) or X2 (which = 1, pin A1)
  // against the rail (AVCC), so the result is a fraction of the rail.
  virtual uint16_t readInputSense(uint8_t which) = 0;
  // 10-bit reading of the ATmega's internal 1.1 V bandgap against AVCC.
  // rail = 1.1 V * 1023 / code (bandgap tolerance is about +-10%).
  virtual uint16_t readBandgap() = 0;

  // The Nano's L LED (D13, shared with SPI SCK).
  virtual void setLed(bool on) = 0;
  // SW3 (learn/stop) as a raw 10-bit analog reading: low = pressed.
  virtual uint16_t readButton() = 0;

  // The ATmega328P's 1 KB EEPROM. Write only changes bytes that differ
  // (each cell survives about 100,000 writes).
  virtual uint8_t eepromRead(uint16_t addr) = 0;
  virtual void eepromWrite(uint16_t addr, uint8_t value) = 0;

  virtual void delayMs(uint16_t ms) = 0;
  virtual uint32_t millis() = 0;

  // One line of serial output (the implementation adds the newline).
  virtual void println(const char* line) = 0;
 protected:
  // Not virtual: a virtual destructor would link malloc/free (about
  // 600 bytes of flash) for a delete the firmware never does.
  ~Hal() {}
};

}  // namespace eqprop
