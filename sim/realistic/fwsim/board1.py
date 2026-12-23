"""Board 1 (Rev B.1, first real board, 2026-12-23): measured numbers and a model fitted to them.

The measured numbers are board 1's first self-test and training run (the repo's firmware, Nano USB
power, room temperature not measured), from its serial log (bring-up records go in docs/bench/). The fitted board starts from
nominal parts and fits only what the self-test can see:
  * supply: the rail the self-test computed from the node centers
  * the four BAT42W diodes (one lot: Is, N), from the node swing and split
  * the pots in packages 6 and 7 (weights 13-16, the hidden-to-output weights), from how far
    the split pulls YP/YN short of H1/H2 and from the pump swing
  * the DAC zero codes (offset of each channel)
  * the YP/YN buffer offsets, from the measured YP - YN offset
  * noise, from the calibration's per-node noise and the self-test's ADC noise

    python3 -m fwsim.board1          # fit, print measured vs model, save results/board1_fit.json
"""
import json
import os

import numpy as np
from scipy.optimize import least_squares

from board_model.parts import nominal_board, Diode, Pot, N_TAPS, POT_RAB_NOM, ADC_LSB
from board_model.board import BoardPhysics

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "results", "board1_fit.json")

MEASURED = {
    "rail_from_nodes_v": 4.918,
    "pump_swing_mv": {"YP": 55.969, "YN": 55.875},
    "pump_moves_others_mv": {"YP": 7.750, "YN": 7.766},
    "zero_codes": (2467, 2470),
    "node_high_minus_low_mv": {"H1": 498.0, "H2": 497.0, "YP": 497.6, "YN": 497.5},
    "node_centers_spread_mv": 1.086,
    "split_mv": {"H1": 248.3, "H2": 248.0, "YP": 235.5, "YN": 233.9},
    "adc_noise_uv": 79,
    "yp_minus_yn_offset_uv": 7,
    "cal_noise_uv": {"H1": 88, "H2": 109, "YP": 105, "YN": 114},
    "settle_inputs_ms": 10, "settle_pumps_ms": 0, "settle_used_ms": 17,
    "averaging": 16, "nudge_na": 1000, "codes_per_ua": (527, 528),
    "epochs": 64, "restarts": 0, "final_preds_mv": (80.1, 234.7, 241.4, 86.3),
}

NODES = ("H1", "H2", "YP", "YN")
TEMP = 22.0          # not measured; a room
KLOW, KHIGH, KSPLIT = (9, 10), (11, 12), (9, 12, 13, 16)   # 1-based weights at tap 256


def make_board(p, vcc=MEASURED["rail_from_nodes_v"]):
    """p: dict of fitted values -> board_model.parts.Board."""
    b = nominal_board(vcc=vcc)
    for d in range(4):
        b.diodes[d] = Diode(p["is"], p["n"], p.get("rs", 8.5), 0.65)
    for k in (12, 13):
        b.pots[k] = Pot(POT_RAB_NOM * p["rab6"], 75.0, np.zeros(N_TAPS))
    for k in (14, 15):
        b.pots[k] = Pot(POT_RAB_NOM * p["rab7"], 75.0, np.zeros(N_TAPS))
    b.dac = dict(b.dac, offA=p.get("offA", 0.0), offB=p.get("offB", 0.0))
    b.buf_vos = dict(b.buf_vos, YP=p.get("vos_yp", 0.0), YN=p.get("vos_yn", 0.0))
    return b


def taps_for(ones):
    t = np.zeros(16, dtype=int)
    for w in ones:
        t[w - 1] = 256
    return t


def zero_code(ph, ch):
    """The code whose pump current is zero into a mid-rail load (what POST test 5 finds)."""
    vm = ph.v["VMID_PUMP"]
    lo, hi = 1500, 3500
    c0 = lambda code: sum(ph.pump_norton(ch, ph.dac_voltage(ch, code))[:2] * np.array([1, vm]))
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if c0(mid) < 0:
            lo = mid
        else:
            hi = mid
    return hi if abs(c0(hi)) < abs(c0(lo)) else lo


def post_numbers(b, temp=TEMP):
    """Test 5 and test 6 quantities, noiseless, as the firmware computes them (mV)."""
    ph = BoardPhysics(b, temp)
    za, zb = zero_code(ph, "A"), zero_code(ph, "B")
    vz = (ph.dac_voltage("A", za), ph.dac_voltage("B", zb))

    def nodes(taps, vdac=vz):
        st = ph.solve(taps, (0, 0), vdac=vdac)
        return np.array([st[n] + b.buf_vos[n] for n in NODES])

    out = {"zero_codes": (za, zb)}
    t0 = np.zeros(16, dtype=int)
    for ch, own, other, code in (("A", 2, 3, za), ("B", 3, 2, zb)):
        up = list(vz)
        dn = list(vz)
        i = 0 if ch == "A" else 1
        up[i] = ph.dac_voltage(ch, code + 250)
        dn[i] = ph.dac_voltage(ch, code - 250)
        a, c = nodes(t0, tuple(up)), nodes(t0, tuple(dn))
        name = NODES[own]
        out.setdefault("pump_swing_mv", {})[name] = 1e3 * (a[own] - c[own])
        out.setdefault("pump_moves_others_mv", {})[name] = 1e3 * max(abs(a[j] - c[j]) for j in range(4) if j != own)
    lo, hi, sp = nodes(taps_for(KLOW)), nodes(taps_for(KHIGH)), nodes(taps_for(KSPLIT))
    center = (hi + lo) / 2
    out["node_high_minus_low_mv"] = {n: 1e3 * (hi[k] - lo[k]) for k, n in enumerate(NODES)}
    out["node_centers_spread_mv"] = 1e3 * (center.max() - center.min())
    d = np.array([-1, 1, -1, 1])
    out["split_mv"] = {n: 1e3 * (sp[k] - center[k]) * d[k] for k, n in enumerate(NODES)}
    out["rail_from_nodes_v"] = 2 * center.mean()
    return out


def residuals(x):
    p = dict(is_=None)
    p = {"is": 10 ** x[0], "n": x[1], "rab6": x[2], "rab7": x[3]}
    m = post_numbers(make_board(p))
    r = []
    for n in NODES:
        r.append((m["node_high_minus_low_mv"][n] - MEASURED["node_high_minus_low_mv"][n]) / 1.0)
        r.append((m["split_mv"][n] - MEASURED["split_mv"][n]) / 0.5)
    for n in ("YP", "YN"):
        r.append((m["pump_swing_mv"][n] - MEASURED["pump_swing_mv"][n]) / 0.3)
        r.append((m["pump_moves_others_mv"][n] - MEASURED["pump_moves_others_mv"][n]) / 0.3)
    return np.array(r)


def fit():
    x0 = np.array([-7.0, 1.08, 1.0, 1.0])
    res = least_squares(residuals, x0, bounds=([-8.5, 1.0, 0.75, 0.75], [-5.5, 1.3, 1.25, 1.25]),
                        diff_step=1e-3)
    p = {"is": 10 ** res.x[0], "n": res.x[1], "rab6": res.x[2], "rab7": res.x[3]}
    # DAC offsets: shift each channel so the zero code lands where board 1's did
    b = make_board(p)
    ph = BoardPhysics(b, TEMP)
    lsb = 2 * b.dac["vref"] / 4096
    for ch, key, want in (("A", "offA", MEASURED["zero_codes"][0]), ("B", "offB", MEASURED["zero_codes"][1])):
        p[key] = (zero_code(ph, ch) - want) * lsb
    # YP - YN offset at the "equal" state is mostly the buffers: split the 7 uV between them
    p["vos_yp"], p["vos_yn"] = 3.5e-6, -3.5e-6
    return p, res


def main():
    p, res = fit()
    m = post_numbers(make_board(p))
    rows = []
    for key in ("node_high_minus_low_mv", "split_mv", "pump_swing_mv", "pump_moves_others_mv"):
        for n, v in m[key].items():
            rows.append((f"{key}:{n}", MEASURED[key][n], round(v, 2)))
    rows.append(("zero_codes", MEASURED["zero_codes"], m["zero_codes"]))
    rows.append(("rail_from_nodes_v", MEASURED["rail_from_nodes_v"], round(m["rail_from_nodes_v"], 4)))
    rows.append(("node_centers_spread_mv", MEASURED["node_centers_spread_mv"], round(m["node_centers_spread_mv"], 3)))
    for r in rows:
        print(f"{r[0]:32s} measured {r[1]!s:>14s}  model {r[2]!s:>14s}")
    print("fitted:", {k: (float(f"{v:.4g}") if isinstance(v, float) else v) for k, v in p.items()}, "cost", res.cost)
    with open(OUT, "w") as f:
        json.dump({"params": p, "rows": rows, "measured": MEASURED, "temp_assumed": TEMP}, f, indent=1, default=str)


if __name__ == "__main__":
    main()
