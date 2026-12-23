"""How often does the calibration's settle test trip on noise alone? (board-1 model, no slow path)

    python3 -m fwsim.settle_trip [runs]
Runs POST + calibration (one epoch) on the board-1 fit with the select-line fight current off,
at board 1's noise and at twice its supply noise, and counts settle_inputs / settle_pumps > 0.
"""
import json
import sys
from collections import Counter
from multiprocessing import Pool

from fwsim import run as R
from fwsim.board1 import make_board, TEMP, OUT as FIT


def one(a):
    seed, white, sel, sw = a
    p = json.load(open(FIT))["params"]
    ex = dict(r_sup=2.0, supply_white=white, ads_clock=1.0, bandgap_v=1.1)
    o = R.run_board(seed, temp=TEMP, board=make_board(p), extras=ex, sel_current=sel, sw=sw, max_epochs=1)
    c = o["cal"]
    return a, c.get("settle_inputs"), c.get("settle_pumps"), max(c.get(f"noise_{n}", 0) for n in ("H1", "H2", "YP", "YN"))


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 48
    jobs = [(s, w, False, (0, 0)) for w in (0.18e-3, 0.36e-3) for s in range(n)]
    jobs += [(s, 0.18e-3, True, sw) for sw in ((0, 0), (0, 1)) for s in range(n // 2)]
    with Pool(4) as pool:
        res = pool.map(one, jobs)
    groups = {}
    for a, si, sp, nz in res:
        groups.setdefault(a[1:], []).append((si, sp, nz))
    for k, v in groups.items():
        print(f"supply {k[0]*1e3:.2f} mV, fight current {'on' if k[1] else 'off'}, switches {k[2]}: {len(v)} runs,",
              "settle_inputs", dict(Counter(x[0] for x in v)), "settle_pumps", dict(Counter(x[1] for x in v)),
              "worst node noise", min(x[2] for x in v), "-", max(x[2] for x in v), "uV")


if __name__ == "__main__":
    main()
