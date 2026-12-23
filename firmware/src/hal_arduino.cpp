#include "hal_arduino.h"

#include <Arduino.h>
#include <SPI.h>
#include <avr/eeprom.h>

#include "pins.h"
// I2C: the small polled driver in twi_master.h by default (saves 1.8 KB
// of flash and 216 B of RAM), or Arduino's Wire library when built with
// -DEQPROP_USE_WIRE (pio run -e nano_wire), as a fallback for bring-up.
// Both give up on any I2C wait after 3 ms, so a missing or stuck ADS1115
// fails the self-test instead of hanging.
#ifdef EQPROP_USE_WIRE
#include <Wire.h>
#else
#include "twi_master.h"
#endif

namespace {
// MCP4251 and MCP4822 both take modes 0,0 and 1,1 and run to 10 MHz and
// 20 MHz; 1 MHz leaves plenty of margin on the board's long SPI traces.
const SPISettings kSpi(1000000, MSBFIRST, SPI_MODE0);
}  // namespace

void ArduinoHal::begin() {
  // Every chip select high and an output before SPI starts, so no chip
  // sees the first clock edges.
  for (uint8_t i = 0; i < 9; i++) {
    digitalWrite(pins::kChipSelect[i], HIGH);
    pinMode(pins::kChipSelect[i], OUTPUT);
  }
  pinMode(pins::kMuxA, INPUT);
  pinMode(pins::kMuxB, INPUT);
  SPI.begin();
  // MISO has no pull-up on the board; keep it from floating when no
  // chip drives it (a missing chip then reads back as all ones).
  pinMode(pins::kMiso, INPUT_PULLUP);
#ifdef EQPROP_USE_WIRE
  Wire.begin();
  Wire.setClock(400000);
  // Wire waits forever by default; time out and reset the TWI unit.
  Wire.setWireTimeout(3000, true);
#else
  twi::begin(400000);
#endif
}

uint16_t ArduinoHal::spi16(uint8_t dev, uint16_t word) {
  // beginTransaction also turns the SPI hardware back on after setLed()
  // turned it off.
  SPI.beginTransaction(kSpi);
  digitalWrite(pins::kChipSelect[dev], LOW);
  uint16_t r = SPI.transfer16(word);
  digitalWrite(pins::kChipSelect[dev], HIGH);
  SPI.endTransaction();
  // Give D13 back to the L LED if it should be lit (SCK idles low).
  if (ledOn_) setLed(true);
  return r;
}

#ifdef EQPROP_USE_WIRE
bool ArduinoHal::i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) {
  Wire.beginTransmission(addr);
  Wire.write(data, len);
  return Wire.endTransmission() == 0;  // 2/3 = NACK, 5 = timeout
}

bool ArduinoHal::i2cRead(uint8_t addr, uint8_t* data, uint8_t len) {
  if (len == 0) return false;
  uint8_t got = Wire.requestFrom(addr, len);  // 0 on NACK or timeout
  for (uint8_t i = 0; i < got; i++) {
    int c = Wire.read();
    if (i < len) data[i] = static_cast<uint8_t>(c);
  }
  return got == len;
}
#else
bool ArduinoHal::i2cWrite(uint8_t addr, const uint8_t* data, uint8_t len) {
  return twi::write(addr, data, len);
}

bool ArduinoHal::i2cRead(uint8_t addr, uint8_t* data, uint8_t len) {
  return twi::read(addr, data, len);
}
#endif

void ArduinoHal::driveInputs(bool x1High, bool x2High) {
  // The switches feed MUX_A/B through 10k, so driving the pins wins
  // (at most 0.5 mA through the resistor).
  digitalWrite(pins::kMuxA, x1High ? HIGH : LOW);
  digitalWrite(pins::kMuxB, x2High ? HIGH : LOW);
  pinMode(pins::kMuxA, OUTPUT);
  pinMode(pins::kMuxB, OUTPUT);
}

void ArduinoHal::releaseInputs() {
  pinMode(pins::kMuxA, INPUT);
  pinMode(pins::kMuxB, INPUT);
  digitalWrite(pins::kMuxA, LOW);  // no internal pull-up
  digitalWrite(pins::kMuxB, LOW);
}

uint16_t ArduinoHal::readInputSense(uint8_t which) {
  uint8_t pin = which ? pins::kX2Sense : pins::kX1Sense;
  analogRead(pin);  // first reading after a channel change can lag
  return static_cast<uint16_t>(analogRead(pin));
}

uint16_t ArduinoHal::readBandgap() {
  // Reference AVCC, input the internal 1.1 V bandgap (MUX = 1110).
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);
  delay(2);  // let the bandgap and reference settle
  uint16_t v = 0;
  for (uint8_t i = 0; i < 2; i++) {  // first conversion is discarded
    ADCSRA |= _BV(ADSC);
    while (ADCSRA & _BV(ADSC)) {
    }
    v = ADC;
  }
  return v;
}

void ArduinoHal::setLed(bool on) {
  // While SPI is enabled the hardware owns D13 (SCK). Turn SPI off so the
  // pin follows digitalWrite. Every chip select is high at this point, and
  // the MCP4251 and MCP4822 ignore SCK while deselected.
  SPCR &= static_cast<uint8_t>(~_BV(SPE));
  digitalWrite(pins::kLed, on ? HIGH : LOW);
  ledOn_ = on;
}

uint16_t ArduinoHal::readButton() {
  // A6 is analog-only; analogRead sets the AVCC reference itself.
  return static_cast<uint16_t>(analogRead(pins::kLearnButton));
}

uint8_t ArduinoHal::eepromRead(uint16_t addr) {
  return eeprom_read_byte(reinterpret_cast<const uint8_t*>(addr));
}

void ArduinoHal::eepromWrite(uint16_t addr, uint8_t value) {
  eeprom_update_byte(reinterpret_cast<uint8_t*>(addr), value);
}

void ArduinoHal::delayMs(uint16_t ms) { delay(ms); }

uint32_t ArduinoHal::millis() { return ::millis(); }

void ArduinoHal::println(const char* line) { Serial.println(line); }
