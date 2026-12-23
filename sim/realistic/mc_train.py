"""Monte Carlo: train XOR on many simulated boards and report how often it works.

Usage:  python3 mc_train.py <experiment> [n_boards] [out.json]
Experiments are defined in EXPERIMENTS below. Each board i uses board seed i, init seed i,
temperature and supply drawn from the board seed, so experiments are paired: the same
board/init appears in every experiment and differences are caused by the changed factor.
"""

import json
import sys
import time
from dataclasses import replace
from multiprocessing import Pool

import numpy as np

from board_model import parts
from board_model.parts import sample_board, nominal_board
from board_model.hardware import SimHardware
from board_model.board import BoardPhysics
from board_model.firmware_model import FirmwareConfig, train, evaluate, PATTERNS


def board_for(i, exp):
    kind = exp.get("board", "real")
    if kind == "nominal":
        b = nominal_board()
    else:
        b = sample_board(10_000 + i, diode_is_range=exp.get("diode_is_range", parts.DIODE_IS_RANGE))
    rng = np.random.default_rng(20_000 + i)
    temp = rng.uniform(0, 40) if exp.get("temp", "mc") == "mc" else float(exp["temp"])
    vcc = b.vcc if kind != "nominal" else 5.0
    for knob in exp.get("idealize", []):
        idealize(b, knob)
    if "diode" in exp:
        for d in b.diodes:
            for k, v in exp["diode"].items():
                setattr(d, k, v)
    if "leak" in exp:
        for k in b.leak25:
            b.leak25[k] = exp["leak"] * (1 if rng.random() < 0.5 else -1)
    return b, temp, vcc


def idealize(b, knob):
    n = nominal_board()
    if knob == "pots":            # exact 100k, 75 ohm, linear segments, exact 2.49k
        b.pots, b.r_series = n.pots, n.r_series
    elif knob == "diodes":        # repo diode (Is 1e-7, N 1.1, Rs 0), still temperature dependent
        b.diodes = n.diodes
    elif knob == "offsets":       # all op-amp/comparator/buffer offsets and resistor tolerances
        b.vos, b.drift, b.buf_vos = n.vos, n.drift, n.buf_vos
        b.r_div, b.pump, b.pred_r, b.thr_r = n.r_div, n.pump, n.pred_r, n.thr_r
        b.mux_ron = n.mux_ron
    elif knob == "dac":
        b.dac = n.dac
    elif knob == "adc_cal":
        b.adc = n.adc
    elif knob == "leak":
        b.leak25 = n.leak25


def run_one(args):
    i, exp = args
    b, temp, vcc = board_for(i, exp)
    hw_kw = exp.get("hw", {})
    hw = SimHardware(b, temp, vcc, seed=i, **hw_kw)
    cfg = FirmwareConfig(**{**exp.get("fw", {}), "seed": 30_000 + i})
    t0 = time.time()
    out = train(hw, cfg)
    ph = hw.ph
    if cfg.ideal:
        preds = [ph.solve(R=1.0 / out.G, x=x)["YP"] - ph.solve(R=1.0 / out.G, x=x)["YN"] for x, _ in PATTERNS]
        ok = all((p > 0.15) == (t > 0.15) for p, (_, t) in zip(preds, PATTERNS))
        ev = dict(preds=preds, ok=ok, leds=None)
    else:
        ev = evaluate(ph, out.taps, out.zero_codes)
    res = dict(i=i, temp=temp, vcc=vcc, converged=out.converged_fw, epochs=out.epochs,
               loss=out.loss_fw, ok=ev["ok"], preds=[float(p) for p in ev["preds"]],
               leds=ev["leds"], conversions=out.conversions, restarts=out.restarts_used,
               diode_is=float(b.diodes[0].Is), secs=time.time() - t0,
               green_flips=int(getattr(hw, "green_flips", 0)))
    if not cfg.ideal:
        # margin to the comparator thresholds (worst pattern), volts
        up, dn = ev["thr_up"], ev["thr_dn"]
        m = []
        for p, (_, t) in zip(ev["preds"], PATTERNS):
            m.append(p - up if t > 0.15 else dn - p)
        res["margin"] = float(min(m))
        res["taps"] = [int(t) for t in out.taps]
        res["zero_codes"] = list(out.zero_codes)
        # robustness of the stored weights: same taps after temperature / supply change
        drift = {}
        for dT in (-10, -5, 5, 10):
            ph2 = BoardPhysics(b, temp + dT, vcc)
            drift[f"T{dT:+d}"] = evaluate(ph2, out.taps, out.zero_codes)["ok"]
        for dv in (-0.15, 0.15):
            ph2 = BoardPhysics(b, temp, vcc + dv)
            drift[f"V{dv:+.2f}"] = evaluate(ph2, out.taps, out.zero_codes)["ok"]
        res["drift_ok"] = drift
    return res


FW_FIXED = dict(nudge="fixed")
FW_REPO = dict(nudge="repo")
EXPERIMENTS = {
    # repo-equivalent physics and algorithm (continuous weights, exact voltages), nominal parts, 25 C
    "ideal_repo": dict(board="nominal", temp=25, fw=dict(nudge="repo", ideal=True)),
    "ideal_fixed": dict(board="nominal", temp=25, fw=dict(nudge="fixed", ideal=True)),
    # full realistic board, both nudge styles
    "real_repo": dict(fw=FW_REPO),
    "real_fixed": dict(fw=FW_FIXED),
    # attribution: realistic everything, except one factor made ideal
    "real_fixed_idealpots": dict(fw=FW_FIXED, idealize=["pots"]),
    "real_fixed_idealdiodes": dict(fw=FW_FIXED, idealize=["diodes"]),
    "real_fixed_idealoffsets": dict(fw=FW_FIXED, idealize=["offsets"]),
    "real_fixed_noiseless": dict(fw=FW_FIXED, hw=dict(adc_noise=0.0, supply_white=0.0, supply_drift=0.0)),
    "real_fixed_25C": dict(fw=FW_FIXED, temp=25),
    "real_fixed_nozerocal": dict(fw={**FW_FIXED, "calibrate_pump_zero": False}),
    "real_fixed_navg1": dict(fw={**FW_FIXED, "n_avg": 1}),
    "real_fixed_navg32": dict(fw={**FW_FIXED, "n_avg": 32}),
    "real_fixed_supply5x": dict(fw=FW_FIXED, hw=dict(supply_white=1.5e-3, supply_drift=1e-3)),
    "real_fixed_restart3": dict(fw={**FW_FIXED, "restarts": 3, "max_epochs": 10000}),
    "real_repo_restart3": dict(fw={**FW_REPO, "restarts": 3, "max_epochs": 10000}),
    # Green LED current mismatch moves +5 V when the comparator flips (70 uA x R)
    "real_fixed_green1p5": dict(fw=FW_FIXED, hw=dict(green_shift=70e-6 * 1.5)),
    "real_fixed_green3": dict(fw=FW_FIXED, hw=dict(green_shift=70e-6 * 3.0)),
    "real_fixed_green_x4": dict(fw=FW_FIXED, hw=dict(green_shift=4 * 70e-6 * 3.0)),
    # corners
    "corner_leak100n": dict(fw=FW_FIXED, leak=100e-9),
    "corner_diode_lowIs": dict(fw=FW_FIXED, diode_is_range=(2e-8, 3e-8)),
    "corner_diode_highIs": dict(fw=FW_FIXED, diode_is_range=(2e-7, 3e-7)),
    "corner_vendor_diode": dict(fw=FW_FIXED, diode=dict(Is=87.5e-6, N=3.51, Rs=0.0181, EG=0.69)),
}


def main():
    name = sys.argv[1]
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 100
    outp = sys.argv[3] if len(sys.argv) > 3 else f"results/{name}.json"
    exp = EXPERIMENTS[name]
    t0 = time.time()
    with Pool(4) as pool:
        res = pool.map(run_one, [(i, exp) for i in range(n)], chunksize=1)
    ok = np.mean([r["ok"] for r in res])
    conv = np.mean([r["converged"] for r in res])
    ep = [r["epochs"] for r in res if r["converged"]]
    summary = dict(experiment=name, n=n, exp=exp, success=float(ok), converged=float(conv),
                   epochs_median=float(np.median(ep)) if ep else None,
                   epochs_p90=float(np.percentile(ep, 90)) if ep else None,
                   wall_s=time.time() - t0)
    json.dump(dict(summary=summary, runs=res), open(outp, "w"), indent=1, default=str)
    print(json.dumps(summary, default=str))


if __name__ == "__main__":
    main()
