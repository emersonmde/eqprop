"""Does the firmware's weight update point the right way on the realistic board?

For each training epoch, the firmware's own gradient is recovered from its
weight floats before and after the update (grad = (g_before - g_after) / lr,
weights pinned at a range end left out). The reference is the EqProp
gradient a perfect instrument would get on the same simulated board at the
same taps: true node voltages from the board model, no noise, ideal pump
currents of +-nudge, same formula and same per-case nudge sign as the
firmware. Prints the cosine between the two per epoch, and how often each
weight's sign agrees.

    python3 -m fwsim.gradcheck [boards] [first]
"""
import ctypes as C
import sys

import numpy as np

from board_model.board import SRC, DST
from board_model.firmware_model import PATTERNS, true_zero_code
from fwsim import run as R

LR = 4e-8          # firmware trainer.h kLearningRate
CLAMP_TOL = 1e-12


def one(i):
    lib = C.CDLL(R.ensure_built())
    lib.fw_state.restype = C.POINTER(R.FwState)
    ab = R.AnalogBoard(i)
    ab.state = lib.fw_state().contents
    ab._selcb = R.LEDCB(ab.sel)
    lib.fw_set_selcb(ab._selcb)
    cbs = (R.CONVERT(ab.convert), R.SENSE(ab.sense), R.BANDGAP(ab.bandgap), R.LEDCB(ab.led),
           R.LINE(ab.line), R.GSNAP(ab.gsnap))
    cfg = R.FwConfig(ads_clock=ab.ads_clock, press_at_ms=500.0, press_ms=150.0,
                     max_epochs=0, sw1=0, sw2=0)
    res = R.FwResult()
    lib.fw_run(C.byref(cfg), *cbs, C.byref(res))
    s = R.summarize(i, ab, res, 0, 0.0, False)
    nudge = s["nudge_na"] * 1e-9
    ph = ab.ph
    vz = (ph.dac_voltage("A", true_zero_code(ph, "A")), ph.dac_voltage("B", true_zero_code(ph, "B")))
    snaps = [g for (_, g) in ab.gsnaps]
    # snaps: calibration, random start, one per epoch, then the final restore of the best
    # weights (not an epoch, so left out)
    n_ep = s["epochs"]
    ep_snaps = snaps[-(n_ep + 2):-1]
    pairs = list(zip(ep_snaps[:-1], ep_snaps[1:]))
    gmin = min(g.min() for g in snaps)
    gmax = max(g.max() for g in snaps)
    from board_model.firmware_model import g_to_tap
    cos, agree = [], []
    for g0, g1 in pairs:
        taps = g_to_tap(g0.astype(float))
        fw = (g0.astype(float) - g1.astype(float)) / LR
        free_ok = (g1 > gmin + CLAMP_TOL) & (g1 < gmax - CLAMP_TOL)
        ref = np.zeros(16)
        for x, target in PATTERNS:
            st = ph.solve(taps, x, vdac=vz)
            err = target - (st["YP"] - st["YN"])   # the trainer's prediction: YP - YN at the ADC
            sgn = 1.0 if err >= 0 else -1.0
            vp = ph.solve(taps, x, vdac=vz, inj=(sgn * nudge, -sgn * nudge))
            vn = ph.solve(taps, x, vdac=vz, inj=(-sgn * nudge, sgn * nudge))
            for k in range(16):
                dp = vp[SRC[k]] - vp[DST[k]]
                dn = vn[SRC[k]] - vn[DST[k]]
                ref[k] += (dp * dp - dn * dn) * abs(err) / (4.0 * nudge)
        a, b = fw[free_ok], ref[free_ok]
        if len(a) < 4 or not np.any(b):
            continue
        cos.append(float(a @ b / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-30)))
        big = np.abs(b) > 0.25 * np.abs(b).max()
        agree.append(float(np.mean(np.sign(a[big]) == np.sign(b[big]))))
    return i, s["epochs"], np.array(cos), np.array(agree)


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 6
    first = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    allc, alla = [], []
    for i in range(first, first + n):
        i, ep, c, a = one(i)
        allc.append(c)
        alla.append(a)
        print(f"board {i}: {ep} epochs, cosine median {np.median(c):.3f} "
              f"(10th pct {np.percentile(c, 10):.3f}), big-weight sign agreement {np.mean(a):.2f}")
    c = np.concatenate(allc)
    a = np.concatenate(alla)
    print(f"all: {len(c)} epochs, cosine median {np.median(c):.3f}, 10th pct {np.percentile(c, 10):.3f}, "
          f"below 0: {np.mean(c < 0):.1%}, big-weight sign agreement {np.mean(a):.2f}")


if __name__ == "__main__":
    main()
