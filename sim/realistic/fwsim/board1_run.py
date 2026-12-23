"""Run the real firmware (repo firmware/) on the board-1 model and compare with board 1's logs.

    python3 -m fwsim.board1_run [runs]      # results/board1_fw.json

The board is fwsim/board1.py's fit (results/board1_fit.json). The model extras below are the
values tuned to board 1:
  * supply_white 0.18 mV (was 0.3 mV): brings the calibration's per-node noise to board 1's
  * r_sup 2.0 ohm: the +5 V path (Nano USB). With SW1 and SW2 the same way, this is about where
    the calibration's input settle turns into 10 ms every time (1.5 ohm: half the time)
  * sw = (0, 0): both switches the same way (not recorded; the 10 ms result implies it)
Each run differs only in its noise stream and the weights' random start.
"""
import json
import os
import sys
from multiprocessing import Pool

import numpy as np

from fwsim import run as R
from fwsim.board1 import make_board, MEASURED, TEMP, OUT as FIT

HERE = os.path.dirname(os.path.abspath(__file__))
EXTRAS = dict(r_sup=2.0, supply_white=0.18e-3, ads_clock=1.0, bandgap_v=1.1)
SW = (0, 0)


def post_value(lines, name):
    for l in lines:
        f = l.split(",")
        if len(f) > 3 and f[2] == name:
            return float(f[3])
    return None


def one(args):
    seed, sel = args
    p = json.load(open(FIT))["params"]
    out = R.run_board(seed, temp=TEMP, board=make_board(p), extras=EXTRAS, sel_current=sel, sw=SW,
                      keep_lines=True)
    out["adc_noise_mv"] = post_value(out["post_lines"], "adc_noise")
    out["offset_mv"] = post_value(out["post_lines"], "adc_offset_yp_minus_yn")
    out["sel_current"] = sel
    return out


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 12
    with Pool(4) as pool:
        runs = pool.map(one, [(s, True) for s in range(n)] + [(s, False) for s in range(n)])
    json.dump(dict(extras=EXTRAS, sw=SW, measured=MEASURED, runs=runs),
              open(os.path.join(HERE, "..", "results", "board1_fw.json"), "w"), indent=1, default=float)
    for sel in (True, False):
        rs = [r for r in runs if r["sel_current"] == sel]
        c = [r["cal"] for r in rs]
        print(f"select-line current {'on' if sel else 'off'}: {len(rs)} runs")
        print("  POST pass", sum(r["post_passed"] for r in rs), "warns", sum(r["post_warn_count"] for r in rs),
              " adc_noise mV", sorted({r["adc_noise_mv"] for r in rs}), " yp-yn mV", sorted({r["offset_mv"] for r in rs}))
        for k in ("noise_H1", "noise_H2", "noise_YP", "noise_YN", "settle_inputs", "settle_pumps",
                  "settle_used", "averaging", "nudge"):
            print(f"  {k}: {sorted(x.get(k) for x in c)}")
        print("  codes/uA", sorted({tuple(r["codes_per_ua"]) for r in rs}))
        ep = [r["epochs"] for r in rs]
        print("  trained", sum(r["fw_pass"] for r in rs), "true", sum(r["true_ok"] for r in rs),
              "restarts", sum(r["restarts"] for r in rs), "epochs", sorted(ep), "median", float(np.median(ep)))
        print("  s/epoch median", round(float(np.median([r["s_per_epoch"] for r in rs])), 3),
              "train s median", round(float(np.median([r["t_train_s"] for r in rs]))))
        print("  final preds (fw) examples", [r["fw_last_preds_mv"] for r in rs[:3]])


if __name__ == "__main__":
    main()
