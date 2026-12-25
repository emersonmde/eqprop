# EqProp XOR board firmware (Rev B.1)

Feature 1: project setup, chip drivers and a power-on self-test.
Feature 2: calibration, the EqProp training core and EEPROM storage of the
trained weights.
Feature 3: standalone use. SW3 starts and stops training, training stops
by itself once XOR is learned, and the board then runs on SW1/SW2 with no
Mac attached.
Feature 4: a per-epoch training log over serial, and a script that plots
it on your Mac (see "Training log").
Feature 5: the board map is generated from one network description in
Python (see "The network as data").
Feature 6: a training run that gets stuck starts again from fresh
weights, and averaging is capped at 16 readings (see "Restart when
stuck").
Feature 7: the self-test measures ADC noise and the offset between the
YP and YN channels, and warns if the noise is too low for training (see
"ADC noise and the YP - YN offset").
Feature 8: once every case is right, training goes on until the smallest
margin is 30 mV, so the green LEDs have room to spare (see "Training on
for margin"); the self-test's node swing limit is 700 mV, so a cold board
no longer warns.
Feature 9: holding SW3 for 3 seconds forgets the trained weights, so the
board can show an untrained XOR and then learn it (see "Demo: untrained,
then trained").
Feature 10: where SW1 and SW2 sit when training starts picks what the
board learns: XOR, AND, OR or NAND (see "Pick what it learns").
Features 9 and 10 have only run on simulated boards so far.

## Using it without the Mac

1. Plug in USB-C power. The self-test runs (about 4 seconds).
2. If weights were saved earlier, they are loaded: the L LED goes off,
   SW1/SW2 set the inputs and the green 0/1 LEDs show the trained answer
   right away. If not, the L LED stays steady on: press SW3 to train.
3. Set SW1 and SW2 for the function you want: both at 0 for XOR (see
   "Pick what it learns" for the others). Press SW3 and let go to train it
   from fresh weights. Training starts when you let go. While it trains,
   the L LED shows the expected answer for the case being measured (on = 1) and the green LEDs show the
   network's answer; watch them agree more often.
4. Once all four cases are right, training goes on for a few more epochs
   until every case clears its threshold by at least 30 mV two epochs in
   a row (or 100 more epochs pass). Then the weights are saved, the L LED blinks slowly three times, then goes off
   and SW1/SW2 drive the inputs again (inference).

Press SW3 during training to stop: the best weights seen so far stay on
the pots. If they got every case right they are saved and the L LED goes
off (trained); if not, nothing is saved and the L LED goes back to steady
on. A button held while the board powers up does nothing until it is
released.

Hold SW3 for 3 seconds to forget the weights. The L LED goes off while
you hold it and comes on steady at 3 seconds: let go then. The pots get
fresh random weights and the saved weights are erased, so the board stays
untrained after a power cycle too, until it trains again. This works when
idle, after a failed run (it also stops the fast flashing), and from a
press that stopped training (keep holding). Letting go after the 3 seconds
does nothing.

## Pick what it learns

The board reads SW1 and SW2 at the moment training starts (when you let go
of SW3) and trains the function they pick:

| SW1 (X1) | SW2 (X2) | Trains | 1 LED lights for (X1X2) |
|---|---|---|---|
| 0 | 0 | XOR | 01, 10 |
| 1 | 1 | AND | 11 |
| 1 | 0 | OR | 01, 10, 11 |
| 0 | 1 | NAND | 00, 01, 10 |

After that the switches don't matter until training is over, and then they
are the inputs again. So check the switches before every press of SW3: if
you've just flipped through the four inputs, they may be sitting on another
function. Training another function replaces the one before it.

The weights are saved with the function they were trained for, so after a
power cycle the board does what it last learned, wherever the switches are.
XOR weights saved by firmware 0.4.0 or 0.5.0 still load. (Going back to
0.5.0 works for XOR weights too; it ignores the others and comes up
untrained.) The L LED works the same for every function. The serial log
names the function in a `FUNCTION,<name>` line when training starts and
when saved weights load.

**Half adder with two boards.** Train one board with both switches at 0
(XOR) and the other with both at 1 (AND). Then set the switches the same on
both boards: the XOR board shows the sum and the AND board the carry.

| X1 | X2 | Sum (XOR board) | Carry (AND board) |
|---|---|---|---|
| 0 | 0 | 0 | 0 |
| 0 | 1 | 1 | 0 |
| 1 | 0 | 1 | 0 |
| 1 | 1 | 0 | 1 |

The Nano reads the switches as X1 and X2 on A0 and A1, behind the input
muxes, with its own drive of the muxes released first. The functions are in
`tools/board_xor_revb1.py`.

All four have only been trained on simulated boards so far, not on a real
one. This firmware on the realistic board model (`sim/realistic`, 144 runs
of each function on 120 sampled boards, 0 to 40 °C):

| | XOR | AND | OR | NAND |
|---|---|---|---|---|
| Trained, right LED for every input | 144 / 144 | 144 / 144 | 144 / 144 | 144 / 144 |
| Runs that needed a fresh start | 0 | 0 | 0 | 0 |
| Epochs, median (worst) | 61 (546) | 56 (118) | 23 (65) | 24 (54) |
| Training time, median (worst) | 104 s (958 s) | 96 s (187 s) | 38 s (104 s) | 40 s (87 s) |
| Smallest margin past the LED's real threshold | 21 mV | 28 mV | 30 mV | 23 mV |

None trains less reliably than XOR.

## What the L LED means

The L LED is the small LED on the Nano itself, next to the power LED.
Each state means one thing, however the board got there:

| L LED | Meaning | What to do |
|---|---|---|
| Steady on | Self-test passed (warnings included), no trained weights loaded | Press SW3 to train |
| Off | Trained weights loaded, from a training run just now or from EEPROM at power-on. SW1/SW2 drive the inputs (inference) | Flip SW1/SW2; press SW3 to train again |
| Following the cases | Training: on = the case being measured should give 1. The green LEDs show the network's answer | Watch, or press SW3 to stop |
| Three slow blinks | Training just passed and the weights are saved; then off | |
| Off while SW3 is held, then steady on at 3 s | The weights were wiped: untrained | Let go of SW3; press it to train |
| Fast flashing (5 a second) | Something is wrong. The serial report says what | See below |

Fast flashing has two causes, and the serial monitor (115200 baud) tells
them apart:

- **Self-test fault** (a `POST,...,FAIL` line). The board stays in its safe
  resting state and does nothing else, SW3 included. Fix the fault and
  power-cycle.
- **A training run that failed** (`TRAIN,done,<epochs>,FAIL,<reason>`):
  `epoch-limit` (3000 epochs without passing, fresh starts included), `measurement` (the ADC
  stopped answering mid-run) or `calibration`. Nothing is saved; the best
  weights stay on the pots. Press SW3 to try again.

## Demo: untrained, then trained

1. Hold SW3 until the L LED comes on steady (3 seconds), then let go.
2. Flip SW1 and SW2 through all four positions. The 0 LED stays lit for
   every one, so 01 and 10 are wrong.
3. Set SW1 and SW2 both back to 0 (that picks XOR), press SW3 and let go.
   Training takes about 2 to 3 minutes on the real
   boards; the L LED blinks slowly three times and goes off when it's
   done.
4. Flip through again: 1 for 01 and 10, 0 for 00 and 11.

The untrained board shows 0 for every input whether the pots hold fresh
random weights (right after the hold) or their power-on mid-scale (after
a power cycle with nothing saved). On the simulated board that held on
300 boards with mixed part tolerances: the output never got within
100 mV of the 132 mV threshold (at most 27 mV with random weights, 3 mV
at mid-scale).

## Build, flash and watch

PlatformIO is a command-line build tool for microcontroller projects. It
downloads the compiler and the Arduino libraries the first time you build.

```
pip install platformio          # once
cd firmware
pio run -e nano                 # build
pio run -e nano -t upload       # build and flash the Nano over USB
pio device monitor              # show the serial report (115200 baud)
pio test -e native              # run the off-board tests on your Mac
```

The off-board tests use a simulated board with random ADC noise. Its
noise generator is written out in `lib/eqprop_sim`, so Linux and macOS
see the same numbers. To check that no test passes only by a lucky draw,
run them with other noise: `EQPROP_SIM_SEED=7 pio test -e native` (any
number; 0 is the default). Every test passed on 2000 seeds for the
self-test and 100 seeds for everything else.

If the upload times out, the Nano may have the old bootloader: change
`board = nanoatmega328new` to `board = nanoatmega328` in platformio.ini.

On macOS, `brew install platformio` also works, and the native tests need
a C++ compiler (`xcode-select --install`). The first build downloads the AVR
compiler and Arduino core, so it takes a few minutes. Expect `nano` at
28,614 bytes of flash and 558 bytes of RAM, `nano_wire` at 30,406 and 774,
and 105 native tests passing. `python3 -m pytest tools` runs the tools'
tests (the plot script needs matplotlib and pyserial).

### First run of a new board

Stop at the first step that goes wrong; the serial report says what failed.
Record the results in `docs/bench/` (board, supply, firmware commit,
self-test and training values).

1. **Before power:** check that the Nano's pins are trimmed, every chip's
   pin 1 mark matches the silkscreen and nothing is bridged. With a
   multimeter on ohms, TP13 (+5V) to TP12 (GND) must not read as a short
   (the reading climbs as the capacitors charge).
2. **Flash over the Nano's USB only**, with the board's USB-C unplugged:
   `pio run -e nano -t upload`.
3. **Self-test:** `pio device monitor -f log2file` shows the report and
   saves it to a file. Opening the port resets the Nano, and the self-test
   takes about 4 seconds. A steady L LED is a pass (`POST,0,result,...,PASS`,
   or `WARN`, which still passes); fast flashing is a fault, and the
   `POST,...,FAIL` line names the test. For test 2 see the Wire build below.
4. **First training:** set SW1 and SW2 both to 0 (XOR), then press SW3 and
   let go (or type `t`). It takes about
   2 to 3 minutes (board 2 took 2.4 minutes from the press), longer in a
   cold room; "Using it without the Mac" describes the
   LEDs. To watch the plot instead, close the monitor and run
   `python3 tools/plot_training.py --port /dev/cu.usbserial-XXXX`
   (`ls /dev/cu.*` shows the name).
5. **Check by hand:** flip SW1/SW2 through all four positions. The green 1
   LED lights for 01 and 10, the 0 LED for 00 and 11.
6. **Standalone:** unplug the Mac and power from USB-C only. After the
   self-test the L LED goes off (saved weights loaded) and SW1/SW2 work as
   in step 5.

### If the ADC test fails: try the Wire build

The default build talks to the ADS1115 with a small I2C driver of its own
(`src/twi_master.*`) instead of Arduino's Wire library, to save flash. It
is tested off-board (a native test of every timeout path, and a simulated
ATmega328P talking to a simulated ADS1115) and ran on both assembled B.1
boards. If the self-test fails test 2 (`POST,2,...,FAIL`, ADC not
answering) and nothing looks wrong with the board, flash the same
firmware with Wire instead:

```
pio run -e nano_wire -t upload
```

If the self-test passes with `nano_wire`, the built-in driver is at fault:
keep using `nano_wire` (it fits, with 314 bytes left under PlatformIO's
30,720-byte limit) and record it in `docs/bench/`. If it fails with both,
the problem is on the board: the ADS1115, its address pin, or SDA/SCL.

Both builds give up on any I2C wait after 3 ms and reset the I2C unit, so a
missing or stuck ADS1115 makes the self-test fail (fast flashing) rather
than hang, and losing the ADC during training ends the run as
`FAIL,measurement`.

## Training from the serial monitor

Training prints the same lines whether SW3 or the serial monitor started
it. Type a letter in `pio device monitor` (no Enter needed):

- `t` same as pressing SW3 when idle; SW1/SW2 pick the function here too.
  One `EPOCH` line per epoch.
- `e` measure the four cases with the current weights (`EVAL` line), checked
  against the function last trained or loaded.
- `r` reload the saved weights.
- `c` forget the weights, the same as holding SW3 for 3 seconds
  (`WEIGHTS,cleared` line).

In the simulation an epoch takes about half a second and XOR is learned
in about 60 epochs (worst seen 150 over 40 starting points), so expect
about a minute. A run that gets stuck starts again by itself (see
"Restart when stuck"); that adds a few minutes.

Starting weights are drawn from the middle fifth of each weight's
conductance range, with a learning rate of 4e-8. The repo's defaults (any
value in the range, learning rate 5e-9) left about 1 run in 5 stuck for
thousands of epochs on the simulated board; the middle fifth with 4e-8
got stuck in 0 of 660 runs (2e-8 and 8e-8 lost 1 to 3 percent).

Lines it prints:

```
CAL,noise_YP,31,uV            noise on each node (32 readings)
CAL,settle_used,2,ms          wait used after each change
CAL,averaging,6,reads         readings averaged per node
CAL,nudge,1000,nA             nudge current
CAL,pump0_codes_per_uA,501,codes
MODE,training | MODE,inference
FUNCTION,XOR|AND|OR|NAND      what a run trains, or what the saved weights just loaded do
CASES,...                     once per run, then one EPOCH line per epoch (see "Training log")
EPOCH,...
TRAIN,restart,<epoch>,<n>     a stuck try started again from fresh weights (n = 1 to 3)
TRAIN,done,<epochs>,PASS|STOPPED|FAIL,<epoch-limit|measurement|calibration>
WEIGHTS,saved | WEIGHTS,restored,0 | WEIGHTS,none,<reason>
WEIGHTS,cleared               SW3 held 3 s (or c): weights forgotten
EVAL,<prediction per case in mV, X1X2 = 00,01,10,11>,<PASS or ->
```

WEIGHTS,none reasons: 1 blank EEPROM, 2 bad marker (also after a wipe),
3 old version, 4 saved for another board map, 5 checksum wrong, 6 a value
out of range.

## Training log

Each training run prints one `CASES` line, then one `EPOCH` line per
epoch (comma-separated, so it opens in a spreadsheet too):

```
CASES,163,132,20,00:0,01:300,10:300,11:0
EPOCH,1,0.090003,2,16,1000,0.0,1,0.0,0,0.0,0,0.0,1
EPOCH,44,0.013669,2,16,1000,97.3,1,228.4,1,226.3,1,85.4,1
TRAIN,done,44,PASS
```

- `CASES`: the class thresholds (163 and 132 mV), the margin a case needs
  beyond them to count as right (20 mV; to pass, training goes on to
  30 mV, see "Training on for margin"), then each case as its inputs
  (X1 then X2) and target output in mV. The targets are the picked
  function's; this example is XOR.
- `EPOCH`: epoch number (from 1), loss (V²), then the settings in use:
  settle time (ms), readings averaged per node, nudge current (nA). Then
  for each case, in the `CASES` order: the measured output YP - YN (mV)
  and 1 if it was right with margin, 0 if not.
- `TRAIN,restart,<epoch>,<n>`: the run was stuck and started again from
  fresh weights after that epoch (see "Restart when stuck"). Epoch
  numbers keep counting across fresh starts.

The settings stay the same through a run today; they are in every line so
that a later fallback step (longer settle, more averaging, bigger nudge)
shows in the log where it happened. The two lines cost about 270 bytes of flash.

### Plotting it on your Mac

`tools/plot_training.py` names the function (from the `CASES` line, so
logs from older firmware work too) and plots the loss and the four outputs over epochs,
with the thresholds drawn in and an x on every case that was wrong that
epoch, and a red dashed line where a stuck run started again. It needs Python 3 with matplotlib (and pyserial to read the Nano
directly):

```
pip3 install matplotlib pyserial
python3 tools/plot_training.py --port /dev/cu.usbserial-XXXX
```

That reads the Nano live, saves everything to `training-<date>-<time>.log`
and redraws after each epoch: press SW3 and watch. Add `--train` to have
the script start training itself once the board is ready. Opening the
port restarts the Nano (as `pio device monitor` does), so the self-test
runs first. Ctrl-C quits. `ls /dev/cu.*` lists the port names; close
`pio device monitor` first, since only one program can hold the port.

For a saved log (from the script, or copied out of `pio device monitor`):

```
python3 tools/plot_training.py run.log              last run in the log
python3 tools/plot_training.py run.log --run 1      first run
python3 tools/plot_training.py run.log --out run.png
python3 tools/plot_training.py run.log --summary    text only
```

`tools/sample_log.txt` is two runs on the simulated board (ADC noise
1 LSB) and `tools/sample_plot.png` is what the script draws for the second.
To make a log from the simulated board yourself:

```
g++ -std=gnu++17 -O2 -Ilib/eqprop_core/src -Ilib/eqprop_sim/src tools/sim_log.cpp lib/eqprop_core/src/*.cpp lib/eqprop_sim/src/*.cpp -o /tmp/sim_log
/tmp/sim_log 2 1.0 5 > my_log.txt          # runs, ADC noise in LSB, seed
/tmp/sim_log 1 1.0 5 11 > and_log.txt      # the same with SW1 and SW2 at 1: AND
python3 -m unittest tools/test_plot_training.py   # the script's tests
```

## Restart when stuck

Some starting weights lead to a wrong answer the network can't train its
way out of (usually one case stuck on the wrong side, or an OR-like
answer). The realistic board simulation in `sim-realistic/` found this
in about 12% of runs, mostly the same runs that fail with ideal parts,
and starting again from new weights fixed every one.

The trainer counts epochs since the loss last got at least 1% better
than the best of the current try. After 150 such epochs, if the last
epoch wasn't right on all four cases, it prints `TRAIN,restart,<epoch>,<n>`
and starts again from fresh weights in the middle fifth of the range
(the same random sequence continues, so each try is different). It does
this up to 3 times; the 3000-epoch limit covers all tries together. The
weights left on the pots at the end are the best measured in any try.

On the simulated board (1,000 boards across part tolerances each):

| Start | Without restarts | With restarts |
|---|---|---|
| Middle fifth (what the firmware uses) | 0 stuck, median 54 epochs | 0 stuck, about 5 restarts in 1,000 runs |
| Anywhere in the range (forces stuck starts) | 155 stuck | 0 stuck, mean 153 epochs |

The native test `test_stuck_start_*` uses one such start on the nominal
board: without restarts it fails after 3000 epochs with the 10 case
wrong; with them it restarts once at epoch 663 and passes at 717. (ADC
noise frees that start within 3000 epochs on about 15 noise seeds in 100,
so the no-restart test tries five.) A stuck
try can keep getting a little better for a few hundred epochs before it
counts as stuck, so a restart on the real board may take a few minutes to
show up. 100 or 250 flat epochs instead of 150 gave the same pass rate
(100 restarts runs that would have passed a bit more often).

## Training on for margin

The comparator that lights the green LEDs sees the same voltage the ADC
measures, but its real thresholds and offsets differ a little from the
nominal 163 and 132 mV the trainer checks against. The realistic
simulation ran this firmware on 60 boards: all trained and lit the right
LEDs, but because training stopped at the first two right epochs (20 mV
past the thresholds), 4 of 36 boards ended with under 20 mV of real
margin, which leaves little room for a real board's surprises.

So "right" still means 20 mV past the threshold, but passing now needs
more: once an epoch is right, training goes on until the smallest margin
over the four cases is at least 30 mV, two epochs in a row. If that
hasn't happened 100 epochs after the first right epoch, the next right
epoch passes anyway. The weights kept are those of the epoch that passed.
Restarts are unchanged (they only happen after a wrong epoch). Nothing new
is printed: the `EPOCH` lines show the four outputs, and the plot shows
the run carrying on past the first all-right epoch.

On the simulated board (100 boards with random part tolerances, buffer
offsets and ADC noise, same boards before and after):

| | Before | After |
|---|---|---|
| Pass | 100 | 100 |
| Epochs (median) | 49.5 | 51 |
| Extra epochs after the first right one | median 1, max 5 | median 3, max 8 |
| Smallest margin at the end | min 20.1, median 30.9 mV; 46 boards under 30 | min 30.5, median 41 mV |

On the real board an epoch takes about 1.6 s, so this adds a few seconds
to a run. The cap was never needed here; `test_margin_cap` checks it with
an unreachable margin.

### Averaging and ADC noise

The ADC rounds to 125 uV steps. Noise on each reading spreads a value
between two steps over both, so the average of many readings lands
between the steps too (dither). Averaging doesn't undo that: the
rounding error left in the average depends on the noise, not on how many
readings are averaged (worst case about 60 uV with no noise, 8 uV at 0.3
of a step, 1 uV at 0.5). Averaging only shrinks the random part.

Training didn't need that either. Over 400 boards each, averaging 4, 8,
16 or 32 readings gave the same pass rate and epochs, at 0.3 and at 1
step of noise; 32 only took about 5 times longer than 4. So averaging is
now capped at 16 (was 32). A quiet board still averages 4 to 6; only a
noisy one reaches 16, where the bigger nudge (2 uA) also starts.

The firmware can't add noise. The ADS1115 datasheet gives about 40 uV rms
at 860 samples per second on this range, a third of a step, which leaves
under 10 uV of rounding error. Self-test 7 measures what the real board
has and warns if it is too low (see "ADC noise and the YP - YN offset").
The `CAL,noise_*` lines from calibration mostly show the rounding: they
read about 60 uV even on a board with almost no noise.

## The network as data

`tools/board_xor_revb1.py` is the one place the board's network is
written down: the sources (X1, its complement, X2, its complement, V_LOW,
V_HIGH), the nodes and their ADC inputs, each weight's two ends and its
pot and wiper, the pumps and their DAC channels, the functions it can
train with the switch position that picks each, and the part values. The network itself (which weight joins what, the nudge
signs, the rails, the XOR dataset, the pot model) is the repo's
`make_xor_network()` in `sim/eqprop/xor.py`, numbered the same way. The
board details the Python `Network` doesn't have (pot chips and wipers,
chip selects, ADC inputs, DAC channels, comparator thresholds, pump
strength) come from the schematic.

`lib/eqprop_core/src/board_map.h` and `board_map.cpp` are generated from
it. Don't edit them by hand:

```
python3 tools/gen_board_map.py            # rewrite both files
python3 tools/gen_board_map.py --check    # exit 1 if they have drifted
python3 -m unittest tools/test_gen_board_map.py
```

The script is plain Python 3 with no packages. It checks the description
first (unknown terminals, a pot wiper used twice, a sample with the wrong
number of input bits, more weights or nodes than `network.h` allows) and
says what is wrong. The generated files are the same C++ as the
hand-written ones were: the firmware built from them was byte-for-byte
the same (27,748 bytes, and 29,556 for the Wire build), so the generator
costs nothing on the Nano.

The tests fail if the two files drift from the description, check the
chip selects against `src/pins.h`, and build a second layout (AND, with
14 weights) to show the generator isn't tied to XOR. When the firmware
sits in the eqprop repo, or `EQPROP_REPO` points at a checkout, they also
check the description against `sim/eqprop/xor.py` and `network.py`
(connections, sizes, outputs, nudge signs, divider, dataset, pot model).
They read those files as text, so numpy and scipy aren't needed.

### Weight resistance

Each weight is a 2.49k resistor into the A pin of one MCP4251-104
channel, with that channel's W and B pins tied together (pins 9/10 for
P0 and 5/6 for P1 on the schematic). The datasheet (DS22060) gives
R_WB = R_AB * N / 256 + R_W, with R_AB 100k +-20% and R_W 75 ohm typical
(160 max at 5.5 V). With W and B joined, the string between the tap and B
is shunted by the wiper resistance, so from the A side:

```
x = R_AB * tap / 256
R = 2.49k + (R_AB - x) + R_W * x / (R_W + x)
```

Tap 0 is 102,490 ohms and tap 256 is 2,565 ohms. The firmware
(`network.h` `tapResistance()`), the simulated board and the description
all use this formula, which is the one the repo's `network.py`
`WeightParams.tap_to_resistance()` already uses, so the repo needs no
change. Before this, the firmware added R_W in series at every tap; that
was off by at most 75 ohms (0.07%, at tap 0), so training didn't change.
Real parts can be 20% off in R_AB and R_W varies with voltage, which the
self-test and calibration handle.

The training and calibration code only reads the generated tables. A new
layout on the same kind of board should need a new description, not new
training code. Still specific to this board: inputs are two on/off lines
through the muxes, the prediction is one difference of two nodes, weights
are MCP4251 pots in series with a fixed resistor, and one ADS1115 reads at
most four nodes.

The board is also a type, `XorRevB1` in `board_map.h`, with one
`constexpr` function returning its sizes, constants and table addresses.
The trainer is a template on that type (`TrainerFor<XorRevB1>`, used as
`Trainer`), so the compiler knows the network's shape: loop limits, array
sizes and float constants are fixed in the code and only the tables are
read from flash.

## Flash and RAM on the Nano

The ATmega328P has 32,256 bytes of flash for the program (with the current
bootloader) and 2,048 bytes of RAM. PlatformIO 6.2 checks both board
settings against 30,720 bytes, the old bootloader's limit, so that is the
limit that matters for these builds. Built with LTO as PlatformIO does:

| Version | Flash | Static RAM |
|---|---|---|
| Feature 2 | 27,986 | 757 |
| Feature 3, first build | 29,722 | 777 |
| Feature 3, after the size work | 27,046 | 511 |
| Feature 3, after review (L LED states, fail reasons) | 27,478 | 520 |
| Same, Wire build (`nano_wire`) | 29,286 | 736 |
| Feature 4 (training log) | 27,748 | 520 |
| Same, Wire build (`nano_wire`) | 29,556 | 736 |
| Feature 5 (generated board map) | 27,748 | 520 |
| Same, datasheet weight formula | 27,926 | 520 |
| Same, Wire build (`nano_wire`) | 29,734 | 736 |
| Feature 6 (restart when stuck, averaging cap) | 28,370 | 525 |
| Same, Wire build (`nano_wire`) | 30,178 | 741 |
| Feature 7 (ADC noise and offset in the self-test) | 28,878 | 549 |
| Same, Wire build (`nano_wire`) | 30,686 | 765 |
| Feature 8 (training on for margin), old flags | 29,162 | 551 |
| Same, Wire build (`nano_wire`), old flags | 30,970 | 767 |
| Feature 8 with `-mcall-prologues` | 28,252 | 551 |
| Same, Wire build (`nano_wire`) | 30,044 | 767 |
| Feature 9 | 28,642 | 556 |
| Feature 9, Wire build (`nano_wire`) | 30,434 | 772 |
| Feature 10 | 28,614 | 558 |
| Feature 10, Wire build (`nano_wire`) | 30,406 | 774 |

With the old bootloader (`board = nanoatmega328`) the limit is 30,720
bytes, and Feature 8 pushed the Wire build past it (30,970). So the build
now uses `-mcall-prologues` (platformio.ini): large functions share one
copy of their register save and restore code. That saves about 900 bytes
and costs a few microseconds per call, nothing next to a 1.6 s epoch.
Feature 8 itself costs about 280 bytes of flash and 2 of RAM.

Feature 9 costs about 390 bytes of flash and 5 of RAM. The Wire build
still fits a Nano with the old bootloader (30,720 bytes), with about
290 bytes to spare.

Feature 10 adds about 490 bytes, which the Wire build didn't have. Four
large functions with one caller each (`calibrate`, `run`, `epoch` and the
serial `e`) are now kept out of their callers (`EQ_NOINLINE`), which saves
about 510: merged into one, they cost the compiler extra code to juggle
values. The price is about 150 bytes more stack at the deepest point of
training, out of about 1,270 free in the Wire build.

What the size work changed:

- **I2C:** `src/twi_master.*`, a polled I2C master with timeouts, replaces
  the Wire library (Wire's interrupt-driven master and slave code and five
  32-byte buffers): 1,802 bytes of flash and 216 of RAM. Checked on a
  simulated ATmega328P with `test_avr/twi_master/run.sh` (needs simavr).
- **Board as a type:** the trainer template above: 622 bytes of flash and
  50 of RAM.
- **No 64-bit math:** ADC microvolt conversions use 32-bit math with the
  same results (a native test compares them against 64-bit math): 252
  bytes. In Feature 7 the last 64-bit divide, in the self-test's pump
  zero fit, became a float divide: 448 bytes.
- **Virtual destructor removed** from `Hal`: it linked malloc/free.
- **`-mcall-prologues`** (Feature 8): about 900 bytes, see above.

Where the rest goes (without LTO, by source file): self-test 9.1 KB,
trainer and SW3 logic 7.8 KB, main 2.0 KB, float math 1.6 KB, drivers
1.5 KB, EEPROM store 1.5 KB, Serial 0.9 KB, 64-bit-free libgcc 0.8 KB,
I2C 0.5 KB. The serial `t`/`e`/`r` commands cost about 0.7 KB and are the
first thing to drop if flash runs short.

## Serial report

CSV means comma-separated values: one line per check, with commas between
the fields, so a spreadsheet or a Python script can read it directly.

```
POST,<test>,<check>,<value>,<min>,<max>,<unit>,<PASS|WARN|FAIL|SKIP|INFO>
```

The first line names the firmware (today `EQPROP,firmware,0.6.0,function-picker`). The last is
one of:

- `POST,0,result,0,0,0,code,PASS`: every check matched the circuit model.
- `POST,0,result,<n>,0,0,warnings,WARN`: the board works, but n
  measurements differ from the model. Training uses the measured values.
- `POST,0,result,<test>,0,0,first_failed_test,FAIL`: a fault that blocks
  training; the number is the first test that failed.

### Faults and warnings

This is a v1 board, and the real parts may not match the simulation. So
each test separates two kinds of check:

- **FAIL (hard):** something that makes training impossible or unsafe. A
  chip doesn't answer, a pot doesn't hold its value, a chip select reaches
  the wrong chip, an input doesn't follow the Nano, a pump doesn't move its
  node, or a node moves the wrong way (swapped channels, open weight).
- **WARN (soft):** a measurement outside the model's expected range while
  the direction is right: pump step size, pump crosstalk or zero point,
  node swing sizes and centers, ADC noise too low for training. The self-test records the measured pump
  zero points and step sizes so training can adapt to this board.

| Test | Name   | What it checks |
|------|--------|----------------|
| 1    | rail   | +5V rail, measured against the ATmega's internal reference (coarse, about +-10%) |
| 2    | adc    | ADS1115 answers at 0x48, registers read their reset values, one conversion completes |
| 3    | pots   | each wiper of U6..U13 reads back what was written, and each chip select reaches only its own chip |
| 4    | inputs | the Nano can set X1 and X2 through the muxes (read back on A0 and A1) |
| 5    | pumps  | each DAC channel moves its own output node the right way by the right amount; finds each pump's zero-current code |
| 6    | nodes  | H1, H2, YP, YN land where the circuit model predicts for three known weight settings |
| 7    | adcnoise | ADC noise at the trainer's sample rate (WARN if too low), and the YP - YN channel offset (INFO) |

Test 6's top limit for node swing is 700 mV: the realistic simulation
found the swing grows about 2.7 mV per degree colder and reached 665 mV
on a board at 0 °C, which warned under the old 650 mV limit.

Tests 5 to 7 are skipped if test 2 or 3 failed. Limits come from a Monte
Carlo run of the circuit model in the repo's sim/eqprop (pot resistance
+-20%, diode leakage x0.3 to x3, references +-1%, rail 4.75 to 5.1 V).

### ADC noise and the YP - YN offset

Test 7 prints two lines:

```
POST,7,adc_noise,0.038,0.025,5000.000,mV,PASS
POST,7,adc_offset_yp_minus_yn,-0.003,,,mV,INFO
```

**Noise.** Training measures nudges much smaller than one 125 uV ADC
step and relies on the ADC's own noise to spread readings over
neighbouring steps (see "Averaging and ADC noise"). Test 7 reads each
node 32 times at 860 samples per second, the trainer's rate, in four
weight settings, and estimates the noise from the spread with the
rounding taken out. Below 25 uV it prints WARN; the self-test still
passes and the L LED behaves as before. On simulated boards with mixed
part tolerances (500 boards at each level) it warns on about 65 in 100
at 0.2 of a step, 13 in 100 at a quarter step, 1 in 500 at 0.3 step (the
datasheet's figure) and never at 0.35 or more. The estimate depends on
where each node's readings sit between two ADC steps, not only on the
noise: a board whose nodes happen to sit near the middle of a step reads
low. Two of the native tests' corner boards (every pot at one extreme)
read low that way about 4 times in 10 at 0.3 step. So treat the number
as a flag rather than a precise figure. A WARN here is a heads-up, not a fault: on the
simulated board training still passed with no noise at all, just slower
(about 86 epochs on average over 30 boards instead of 61). If the real
board warns and then trains slowly or gets stuck, this is the first
suspect.

**Offset.** The trainer compares YP and YN: the prediction is YP - YN.
Test 7 sets W13 to W16 to full and the other weights to off, with the
pumps at zero current. Both outputs then sit within 6 uV of each other on
every simulated board, so the measured YP - YN is the channels' own
offset, mostly from the U17 buffers (up to 1.6 mV each by the datasheet).
On 200 simulated boards the measurement matched the buffer offsets to
within 80 uV (a few percent for very large offsets, because of the pump
zero point below).

The trainer doesn't subtract it. The same buffered YP and YN feed the
comparator that lights the LEDs, so the LEDs see exactly the offset the
trainer sees, and training in that loop learns around it. Subtracting it
would make the trainer's 20 mV pass margin and the LEDs disagree by the
offset. On the simulated board, training passed with buffer offsets of
+-1.6 mV on YP and YN, +-1.6 mV on H1 and H2, and +10 mV on YP alone, and
the LEDs showed the right answer every time, with at least 20 mV of
margin over 30 boards with random offsets. The value is kept in the
self-test result (`ypYnOffsetUv`) in case a later board needs it, for
example one where the ADC and the comparator see the outputs through
different paths.

One side effect: test 5 finds each pump's zero-current code through the
same buffers, so a buffer offset moves that zero by about 4 codes per mV,
which leaves about 9 nA of pump current per mV. Training runs with the
same codes, so it learns around this too.

## Safe start

The first thing `setup()` does, before any delay or serial output: every
chip select high, the mux select pins released (the SW1/SW2 switches
decide), and both DAC channels set to the pump's zero point. The pots
power up at mid-scale by themselves. After the self-test, pass or fail,
the pots go back to mid-scale, the DAC to the measured zero-current code,
and the mux pins are released again.

## Layout

```
platformio.ini
src/main.cpp              setup(), loop(), LED, serial commands
src/pins.h                Arduino pin numbers
src/hal_arduino.*         the only code that touches Arduino APIs
src/twi_master.*          small polled I2C master (instead of Wire)
lib/eqprop_core/src/      board map (generated), network tables, drivers, self-test,
                          trainer (calibration + EqProp, a template on the board),
                          controller (SW3, auto-stop, lights), weights_store (EEPROM),
                          report lines, LED logic
lib/eqprop_sim/src/       simulated board for the native tests (not built for the Nano)
test/test_encoding/       SPI and I2C command words, number formatting
test/test_led/            self-test light (steady on / fast flash)
test/test_post/           self-test against the simulated board, with injected faults, low ADC noise and buffer offsets
                          (incl. ADC stuck busy and I2C timeouts)
test/test_train/          calibration and training (XOR across part tolerances, the other functions on many starts), restart when stuck, low noise, buffer offsets
test/test_store/          EEPROM image: round trip per function, blank, corrupt, old version, other layout,
                          images from before the function picker
test/test_app/            SW3 (debounce, held at power-on, stop, hold to
                          wipe), auto-stop, L LED states, failed runs and
                          retry, ADC lost mid-run, restore, wipe across a
                          power cycle, SW1/SW2 picking the function
test/test_twi/            I2C driver timeouts against a fake TWI unit (test/fake_avr)
test_avr/twi_master/      I2C driver on a simulated ATmega328P (simavr), not part of pio test
tools/board_xor_revb1.py  the network and its functions (one source of truth)
tools/gen_board_map.py    writes board_map.h/.cpp from it; --check for drift
tools/test_gen_board_map.py  its tests: drift, checks, functions, pins, repo match, other layout
tools/plot_training.py    plot a training log (serial port or saved file)
tools/test_plot_training.py  its tests, against tools/sample_log.txt
tools/sim_log.cpp         make a log from the simulated board
tools/sample_log.txt, sample_plot.png  two simulated runs and the plot of one
```
