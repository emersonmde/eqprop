"""Check: the transient netlist at rest equals the DC model (H, Y within a few uV).

Runs 20 sampled boards with random taps, stiff supply and with the realistic supply path,
and compares the ngspice node voltages after 0.1 ms with BoardPhysics.solve.
Usage: python3 -m transient.check_dc   (from sim/realistic)
"""
import json

import numpy as np

from board_model.parts import sample_board
from board_model.board import BoardPhysics
from board_model.firmware_model import true_zero_code
from transient.tran_netlist import run


def main():
    rng = np.random.default_rng(1)
    worst, starts_ic = [], 0
    for s in range(20):
        b = sample_board(10000 + s)
        ph = BoardPhysics(b, float(rng.choice([0.0, 25.0, 40.0])), b.vcc)
        taps = rng.integers(0, 256, 16)
        za, zb = true_zero_code(ph, "A"), true_zero_code(ph, "B")
        v0 = (ph.dac_voltage("A", za), ph.dac_voltage("B", zb))
        st = ph.solve(taps, (0, 1), v0)
        for kw in (dict(r_supply=1e-6, da=False), dict()):
            r = run(ph, taps, (0, 1), v0, [], 0.3e-3, 2e-6, **kw)
            starts_ic += int(r.get("started_from_ic", False))
            worst.append(max(abs(np.interp(0.1e-3, r["t"], r[n]) - st[n.upper()]) for n in ("h1", "h2", "yp", "yn")))
    out = dict(runs=len(worst), max_diff_uV=float(np.max(worst) * 1e6), median_diff_uV=float(np.median(worst) * 1e6),
               runs_started_from_dc_model_state=starts_ic)
    json.dump(out, open("results/transient_check_dc.json", "w"), indent=1)
    print(out)


if __name__ == "__main__":
    main()
