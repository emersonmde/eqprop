#!/bin/sh
# Every Monte Carlo experiment in README part 1, then the summary table. Takes a while.
set -e
cd "$(dirname "$0")"
for e in "ideal_repo 120" "ideal_fixed 120" "real_fixed 160" "real_repo 160" "real_fixed_restart3 120" \
         "real_repo_restart3 120" "real_fixed_idealpots 120" "real_fixed_idealdiodes 120" \
         "real_fixed_idealoffsets 120" "real_fixed_noiseless 120" "real_fixed_25C 120" \
         "real_fixed_nozerocal 120" "real_fixed_navg1 120" "real_fixed_navg32 80" "real_fixed_supply5x 120" \
         "corner_leak100n 80" "corner_diode_lowIs 80" "corner_diode_highIs 80" "corner_vendor_diode 40"; do
  set -- $e
  python3 mc_train.py "$1" "$2"
done
python3 summarize.py
