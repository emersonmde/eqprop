#!/bin/sh
# Checks src/twi_master.cpp on a simulated ATmega328P against a fake
# ADS1115. Needs avr-gcc and simavr (macOS: brew install simavr; Ubuntu:
# apt install simavr libsimavr-dev).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../../src
OUT=${TMPDIR:-/tmp}/twi_sim.$$
mkdir -p "$OUT"
avr-g++ -mmcu=atmega328p -DF_CPU=16000000UL -Os -std=gnu++11 -Wall -Wextra -I"$SRC" \
  "$HERE/avr_main.cpp" "$SRC/twi_master.cpp" -o "$OUT/twi_test.elf"
cc -O1 -Wall "$HERE/harness.c" -o "$OUT/harness" -lsimavr
"$OUT/harness" "$OUT/twi_test.elf"
