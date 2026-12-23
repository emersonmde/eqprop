// Arduino Nano pin map for the EqProp XOR board, Rev B.1.
// Source: emersonmde/eqprop docs/firmware.md and docs/kicad/02-arduino.md.
#pragma once
#include <Arduino.h>

namespace pins {

// Chip selects, indexed like eqprop::Device (pots U6..U13, then the DAC).
// All have 10k pull-ups on the board.
constexpr uint8_t kChipSelect[9] = {
    4,   // CS_POT1  U6
    5,   // CS_POT2  U7
    6,   // CS_POT3  U8
    7,   // CS_POT4  U9
    8,   // CS_POT5  U10
    10,  // CS_POT6  U11 (also the AVR's SS pin: must stay an output for SPI master)
    A2,  // CS_POT7  U12
    A3,  // CS_POT8  U13
    9,   // CS_DAC   U14
};

constexpr uint8_t kMuxA = 2;  // MUX_A, selects X1; SW1 through 10k
constexpr uint8_t kMuxB = 3;  // MUX_B, selects X2; SW2 through 10k
constexpr uint8_t kX1Sense = A0;
constexpr uint8_t kX2Sense = A1;
constexpr uint8_t kLearnButton = A6;  // SW3, analog only, 2.2k pull-up
constexpr uint8_t kMiso = 12;
constexpr uint8_t kLed = 13;          // Nano's L LED, shared with SPI SCK
// A4/A5 are I2C SDA/SCL (twi_master.h). D0/D1 are the serial port. A7 is unused.

}  // namespace pins
