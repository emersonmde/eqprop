# Classic Nano firmware

The firmware is in [firmware/](../firmware/), a PlatformIO project for the classic 5 V Nano
(A000005). [firmware/README.md](../firmware/README.md) covers building, flashing, the serial
report, the self-test, training and the first run of a new board. This page keeps the board-side
contract the firmware implements and what has been verified on hardware. The native schematic and
component manifest are authoritative for physical pin numbers.

## Arduino signal map

| Arduino pin | Board function |
|---|---|
| D0 / D1 | UART RX / TX; reserve for programming and serial diagnostics |
| D2 / D3 | MUX_A / MUX_B; input for manual switches, output for training override |
| D4, D5, D6, D7, D8 | CS_POT1 through CS_POT5 |
| D9 | CS_DAC |
| D10 | CS_POT6; keep configured as inactive-high output when SPI master is used |
| D11 / D12 / D13 | MOSI / MISO / SCK |
| A0 / A1 | X1 / X2 analog observation; read as SW1/SW2 when training starts, to pick the function |
| A2 / A3 | CS_POT7 / CS_POT8 |
| A4 / A5 | I2C SDA / SCL |
| A6 | LEARN_BUTTON, active low, external pull-up; analog read only |
| A7 | Unconnected |

ADS1115 ADDR is grounded; channels AIN0..3 measure buffered H1, H2, YP, YN. MCP4251 commands
preserve the ninth data bit for tap 256. The firmware reads back taps and maps devices and channels
to weights from a board map generated from `firmware/tools/board_xor_revb1.py`. Its tests check
the generated files for drift and the network against `sim/eqprop` (`make_xor_network()`).

## What the firmware does

1. **Self-test** at power-on: rail, ADC, pot read-back and chip-select isolation, input muxes,
   pump direction, step size and zero-current codes, node voltages against the circuit model, ADC
   noise and the YP − YN offset. Safe resting state before and after.
2. **Calibration** before training: noise per node, measured settling for input and pump changes,
   averaging and nudge size.
3. **Training**: the symmetric-nudge rule of `sim/eqprop/training.py` with a fixed nudge current,
   float accumulators per weight and quantized taps, restart from fresh weights when stuck, and
   training on to a 30 mV margin once every case is right. SW1 and SW2 pick the function by where
   they sit when training starts: both 0 XOR, both 1 AND, only SW1 at 1 OR, only SW2 at 1 NAND.
4. **Control and persistence**: SW3 debounce, training started on release of a short press,
   phase-boundary stop, and a 3-second hold that wipes the weights (fresh random weights on the
   pots, saved image invalidated) so the board can be shown untrained; automatic stop when the
   function is learned, EEPROM storage with version, checksum and an ID that says which function
   the weights are for (written only after a passing run), restore at power-on, manual SW1/SW2
   control in inference. State is shown on the Nano's L LED and
   reported over serial.

## Verified

- Off-board: 105 native tests against a simulated board, including part tolerances, injected
  faults, I2C timeouts, SW3 edge cases (including hold to wipe), the four switch-picked functions,
  EEPROM corruption and power-on restore. The realistic
  simulation (`sim/realistic`) also runs the firmware core against a board model with real part
  tolerances, settling and supply effects.
- On hardware, two B.1 boards on 2026-12-23 ([bench record](bench/2026-12-23-b1-bring-up.md)):
  self-test pass with no warnings, calibration, training to pass (64 and 86 epochs), the four XOR
  patterns by hand on both boards, and standalone USB-C use with restored weights on board 1. The
  default build's own I2C driver worked on both boards; the Wire build was not needed. These ran
  firmware 0.4.0 and trained XOR only; the 3-second hold to wipe (0.5.0) and picking the function
  with SW1/SW2 (0.6.0) have not been tried on a board yet.

## Not yet verified on hardware

Held button and repeated presses, stop during training, missing peripherals, power-cycle restore
on board 2, supply extremes and temperature. Compare raw measurements with the realistic
simulation when these are run.
