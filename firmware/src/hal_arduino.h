#pragma once
#include "hal.h"

// Hal for the real board: SPI at 1 MHz mode 0, I2C at 400 kHz with a
// timeout (twi_master.h, not Wire), the Nano's ADC for A0/A1 and the bandgap.
class ArduinoHal : public eqprop::Hal {
 public:
  // Call first in setup(): raises every chip select before SPI starts.
  void begin();

  uint16_t spi16(uint8_t dev, uint16_t word) override;
  bool i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) override;
  bool i2cRead(uint8_t addr, uint8_t* data, uint8_t len) override;
  void driveInputs(bool x1High, bool x2High) override;
  void releaseInputs() override;
  uint16_t readInputSense(uint8_t which) override;
  uint16_t readBandgap() override;
  void setLed(bool on) override;
  uint16_t readButton() override;
  uint8_t eepromRead(uint16_t addr) override;
  void eepromWrite(uint16_t addr, uint8_t value) override;
  void delayMs(uint16_t ms) override;
  uint32_t millis() override;
  void println(const char* line) override;

 private:
  bool ledOn_ = false;
};
