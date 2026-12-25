# Session handoff — B.1

Last updated: 2026-12-24. Read this before resuming fabrication, firmware, debugging or demonstrations.

## Current state

| Stage | Status |
|---|---|
| Electrical design and PCB | B.1 routed, 106 × 88 mm, two layers; reviewed SMD analog design with local libraries and custom rules. Design sources unchanged since the B.1 release commit `f1ba7cc`. |
| Verification | `sim/tests` and `sim/realistic/tests`: 65 tests pass with ngspice available (none skipped). KiCad ERC, DRC and schematic parity clean; 500 connected pins checked against the manifest. Evidence under validation/. |
| Manufacturing | Released as [fab/B.1](../fab/B.1/): the exact Gerber, BOM, placement and assembly-drawing files the boards were made from, with checksums and source hashes. 131 fitted parts (124 SMD, seven THT), 16 copper test points, four mounting holes. A test fails if the design changes without a new release. |
| Firmware | [firmware/](../firmware/): PlatformIO project for the classic Nano. Self-test, calibration, on-board EqProp training, EEPROM weight storage, standalone SW3 use, a 3-second SW3 hold that wipes the weights for an untrained-then-trained demo, SW1/SW2 picking what SW3 trains (XOR, AND, OR or NAND), and a serial training log. Version 0.6.0: `nano` build 28,614 bytes flash / 558 bytes RAM; 105 native tests pass. The boards were tested with 0.4.0 on XOR; the hold to wipe and the function picker are not yet tried on hardware. |
| Physical hardware | Two assembled B.1 boards received and tested on 2026-12-23: both pass the self-test with no warnings, train XOR on the board (64 and 86 epochs) and give the right answer by hand; board 1 also ran standalone on USB-C power. See the [bench record](bench/2026-12-23-b1-bring-up.md), including two open observations. |
| Realistic simulation | [sim/realistic](../sim/realistic/README.md): board model with real part tolerances, settling and supply effects, the firmware run against it, and a fit to board 1. |

## Resume by stage

1. **Fabrication:** to make more B.1 boards, order from the files in fab/B.1 as its README describes. For a design change, follow fabrication.md: export a new release into `fab/<revision>/`; the release test in `sim/tests` fails until that exists.
2. **Programming:** follow firmware/README.md (build, flash, serial report, first run of a new board). The firmware is the reference for the board's measurement and training behaviour; docs/firmware.md keeps the pin map and the remaining acceptance tests.
3. **Debugging:** follow bring-up.md and the firmware's self-test report. Save real observations in `docs/bench/` with board ID, supply, firmware commit, settings, instruments and pass/fail results. Keep raw serial logs out of the repository (`logs/` is ignored).
4. **Demo:** follow operation.md. Verified so far: training, the four XOR patterns by hand on both boards, and standalone USB-C use on board 1.

## Open items

- Board 1's POWER LED (D_PWR1) stays off although +5V measures 4.9 V; board 2's lights. Not investigated.
- Board 1 calibrated 10 ms input settling, board 2 0 ms. The realistic simulation points to the SW1/SW2 positions during calibration; unconfirmed (check in the bench record).
- Not yet tested on hardware: supply extremes, temperature, SW3 edge cases (held, repeated, stop during training), training AND, OR or NAND, the two-board half adder, current draw, reference voltages by meter, oscilloscope stability checks, and power-cycle restore on board 2.

## Design constraints that must survive context resets

- Six clamped nodes: X1, its complement, X2, its complement, V_LOW and V_HIGH. Two diode nonlinear hidden nodes H1/H2; differential output YP−YN. Target 0 V for an answer of 0 and +0.3 V for 1 (XOR: 0 V for 00/11, +0.3 V for 01/10).
- Sixteen weights use eight MCP4251-104E/SL chips, W tied to B, with 2.49 kohm fixed series resistors. Codes are 0..256 inclusive. Resistance/tap calibration is device dependent.
- TMUX1133 input selection, TLV906x references/measurement buffers, ADS1115 sampling, MCP4822 dual DAC and balanced Howland pumps are the current design. Old CD4053/LM324/MCP600x notes do not describe this board.
- Pump current is `2e-6 * (V_DAC - V_MID_PUMP)` A. Free phase uses calibrated active DAC outputs, not shutdown or a hardcoded 2.500 V; the firmware's self-test measures each pump's zero-current code through the ADC. TP5 measures V_MID_PUMP; it is not wired to an ADC channel.
- The nominal model uses beta=1e-6 A/V. The firmware uses a fixed nudge current chosen at calibration (1000 nA on both B.1 boards) and enforces DAC/pump compliance and measured settling. Do not copy obsolete large-beta examples into hardware.
- ADC channels are buffered; the default ±2.048 V PGA setting clips midrail. The firmware selects ±4.096 V. See bring-up.md for range and sequencing.
- SW3 uses analog-only Nano A6, with an external 2.2 kohm pull-up. Prediction LEDs show class, not training/validity status; the Nano's L LED and the serial report show the firmware's state.
- Manual input switches are connected through 10 kohm resistors, allowing MCU override for training. The firmware releases the mux pins after training so SW1/SW2 drive the inputs.
- USB-C supplies nominal 5 V through PTC, reverse blocking and controlled rise time. Use classic 5 V Nano A000005; alternative Nano models/clones are not automatically compatible.

## Evidence limits

The corrected solver checks finite voltages and KCL residuals, retrying stalled solves. Gradient checks cover all four patterns. The realistic simulation adds part tolerances, temperature, noise, settling and supply coupling and runs the unchanged firmware core against them, but its part models are built from datasheet values and assumptions, not vendor models (sim/realistic/README.md lists them). Hardware evidence is two boards at room temperature on USB power; see "Not yet tested" above.

## Repository map and maintenance

Native CAD and intended component/pin manifest are under cad/eqprop-xor/. fab/ holds released manufacturing files, one folder per board revision. firmware/ is the Nano firmware. docs/design.md contains equations and datasheet links; docs/kicad/ contains convenient pin tables, secondary to the native design; docs/bench/ holds bench records. tools/ contains reproducible BOM and manufacturing exports. sim/ and spice/ contain models and regressions, with the realistic board model in sim/realistic/. build/ and logs/ are local and not versioned.

Revision A duplicate documents, stale schematic image, redundant BOM alias and duplicate check reports were removed during cleanup. Git retains previously committed history. Do not delete tests merely because they are not firmware: their purpose is detecting circuit/model regressions.

After each stage, update the status table and record release hashes, firmware commit, measurements or operating steps as applicable. Keep order numbers, prices and supplier contacts out of the repository. Never mark a planned check as passed.
