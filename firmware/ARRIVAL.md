# Board arrival checklist (Rev B.1)

One page, in order. Stop at the first step that goes wrong and send me
the serial log. README.md has the details behind each step.

## Before the boards arrive (Mac only)

1. Unzip `eqprop-firmware.zip`. Putting the `firmware` folder inside your
   repo (`~/workspace/eqprop/firmware`) lets one extra test compare it with
   the repo's Python model; nothing needs committing.
2. Install the tools once:
   - `xcode-select --install` (C++ compiler for the off-board tests; skip if you have it)
   - `brew install platformio` or `python3 -m pip install --user platformio`
   - `python3 -m pip install --user matplotlib pyserial` (for the plot script)
3. First build, in the `firmware` folder. The first run downloads the AVR
   compiler and Arduino core, so it takes a few minutes:
   - `pio run -e nano`: expect about 28,252 bytes of flash (86%) and 551 bytes of RAM
   - `pio run -e nano_wire`: about 30,044 bytes (92%) and 767 bytes of RAM
   - `pio test -e native`: 88 tests, all passing

   These numbers come from the same compiler versions run by hand in the
   cloud. `pio` itself has not run this project yet, so this step is the
   first real check. A difference of a few bytes is fine; an error is not.

## When the boards arrive

4. **Look before power.** The Nano's pins are trimmed, the chips' pin 1
   marks match the silkscreen, and nothing is bridged. With the
   multimeter on ohms, TP13 (+5V) to TP12 (GND) shows no short (the
   reading climbs as the capacitors charge).
5. **Flash over the Nano's USB only** (USB-C unplugged):
   `pio run -e nano -t upload`. If the upload times out, the Nano has the
   old bootloader: change `board = nanoatmega328new` to
   `board = nanoatmega328` in platformio.ini and upload again.
6. **Self-test.** Run `pio device monitor -f log2file` (it saves the log
   to a file). The Nano restarts and the self-test takes about 4 seconds.
   - L LED steady on: passed (`POST,0,result,...,PASS` or `...,WARN`). A WARN still passes.
   - L LED flashing fast: a fault. The `POST,...,FAIL` line says which test.
     If it is test 2 (ADC not answering), flash `pio run -e nano_wire -t upload`
     and run the self-test again.
7. **First training run.** Press SW3 (or type `t` in the monitor). The L
   LED follows the expected answer and the green LEDs show the board's
   answer. Expect about 1 to 2 minutes, up to about 4 in a cold room.
   On a pass the L LED blinks slowly three times, then goes off.
   To watch the plot live instead, close the monitor and run
   `python3 tools/plot_training.py --port /dev/cu.usbserial-XXXX`
   (`ls /dev/cu.*` shows the name).
8. **Check XOR by hand.** Flip SW1 and SW2 through all four positions:
   the green 1 LED lights for 01 and 10, the 0 LED for 00 and 11.
9. **Standalone.** Unplug the Mac, power from USB-C only. After the
   self-test the L LED goes off (saved weights loaded) and SW1/SW2 work
   as in step 8 with no Mac.
10. Send me the log files from steps 6 and 7, pass or fail. They let me
    tune the simulation to your real board.

## First request for Claude Code on your Mac (step 3 only)

> In ~/workspace/eqprop/firmware (a PlatformIO project for an Arduino
> Nano), check that it builds on this Mac. Install PlatformIO if `pio` is
> missing. Then run `pio run -e nano`, `pio run -e nano_wire` and
> `pio test -e native`. Don't change any file and don't upload to a board.
> Report the flash and RAM sizes of both builds, the test count and
> results, and the full text of any error or warning.
