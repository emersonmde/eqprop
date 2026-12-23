"""Step tests on sampled boards (ngspice transient, stiff supply).

For every step the firmware makes (inputs, pumps on, pump flip, pot update) this measures, at the
ADS1115 input pins (after the U17 buffer and 100 ohm / 1 nF):
  - settle time to within 62.5 uV (half an ADC step), 10 uV and 1 uV of the final value
  - the error an ADS1115 860 SPS conversion would see if started S ms after the step
  - overshoot (fraction of the step) and ringing (sign changes of the error) at every op-amp output
The supply is stiff here on purpose; slow supply effects are in supply_tails.py.
Usage: python3 -m transient.step_tests [n_boards]   (from sim/realistic)
"""

import json
import sys

import numpy as np

from board_model.parts import sample_board
from board_model.board import BoardPhysics
from board_model.firmware_model import true_zero_code
from transient.tran_netlist import run
from transient import parts_ac as A

ADC = ["h1adc", "h2adc", "ypadc", "ynadc"]
OPAMP_OUTS = ["vlow", "vhigh", "vmid_h1", "vmid_pump", "oA", "oB", "pred", "h1adc", "ypadc"]
BANDS = (62.5e-6, 10e-6, 1e-6)
T_EV = 100e-6  # after the start-up transient of a run that starts from the DC model's state


def settle_time(t, y, t_ev, band):
    """Last time after t_ev that |y - final| exceeds band (0 if never)."""
    fin = y[-1]
    bad = np.where((np.abs(y - fin) > band) & (t >= t_ev))[0]
    return 0.0 if len(bad) == 0 else float(t[bad[-1]] - t_ev)


def conv_error(t, y, t_ev, delay, i2c=0.1e-3):
    """Mean of (y - final) over one 860 SPS conversion that starts delay + I2C time after the step."""
    t0 = t_ev + delay + i2c
    tt = np.linspace(t0, t0 + A.ADC_TCONV, 400)
    return float(np.mean(np.interp(tt, t, y)) - y[-1])


def overshoot(t, y, t_ev):
    """(overshoot past the final value in % of the step, or None if the step is under 5 mV;
        overshoot in mV; number of times the error changes sign above 1 uV)."""
    m = t >= t_ev
    yy, y0, fin = y[m], y[m][0], y[-1]
    step = fin - y0
    e = yy - fin
    over_v = float(max(np.max(e * np.sign(step)) if abs(step) > 1e-9 else np.max(np.abs(e)), 0.0))
    big = e[np.abs(e) > 1e-6]
    rings = int(np.sum(np.diff(np.sign(big)) != 0)) if len(big) > 2 else 0
    pct = float(over_v / abs(step) * 100) if abs(step) > 5e-3 else None
    return pct, over_v * 1e3, rings


def analyse(res, t_ev, label):
    t = res["t"]
    out = {"label": label, "started_from_ic": bool(res.get("started_from_ic", False)), "settle_s": {}, "conv_err_uV": {}, "step_mV": {}, "opamps": {}}
    for n in ADC:
        y = res[n]
        out["step_mV"][n] = float((y[-1] - np.interp(t_ev, t, y)) * 1e3)
        out["settle_s"][n] = [settle_time(t, y, t_ev, bd) for bd in BANDS]
        out["conv_err_uV"][n] = {f"{d * 1e3:g}ms": conv_error(t, y, t_ev, d) * 1e6
                                 for d in (0.0, 0.1e-3, 0.5e-3, 1e-3, 2e-3)}
    for n in OPAMP_OUTS:
        out["opamps"][n] = overshoot(t, res[n], t_ev)
    return out


def board_cases(seed, rng):
    b = sample_board(seed)
    temp = float(rng.choice([0.0, 25.0, 40.0]))
    ph = BoardPhysics(b, temp, b.vcc)
    taps = rng.integers(0, 256, 16)
    zA, zB = true_zero_code(ph, "A"), true_zero_code(ph, "B")
    v0 = (ph.dac_voltage("A", zA), ph.dac_voltage("B", zB))
    dcode = 500  # 1 uA nudge at 2 uA/V and 1 mV/code
    vplus = (ph.dac_voltage("A", zA + dcode), ph.dac_voltage("B", zB - dcode))
    vminus = (ph.dac_voltage("A", zA - dcode), ph.dac_voltage("B", zB + dcode))
    kw = dict(r_supply=1e-6, da=False)
    stop, tmax = 3e-3, 1e-6
    tests = []
    for x0, x1 in (((0, 0), (1, 1)), ((0, 1), (1, 0)), ((1, 1), (0, 0))):
        r = run(ph, taps, x0, v0, [("x", T_EV, x1)], stop, tmax, **kw)
        tests.append(analyse(r, T_EV, f"inputs {x0}->{x1}"))
    x = (int(rng.integers(0, 2)), int(rng.integers(0, 2)))
    r = run(ph, taps, x, v0, [("dac", T_EV, vplus)], stop, tmax, **kw)
    tests.append(analyse(r, T_EV, "pumps 0 -> +1 uA"))
    r = run(ph, taps, x, vplus, [("dac", T_EV, vminus)], stop, tmax, **kw)
    tests.append(analyse(r, T_EV, "pumps +1 uA -> -1 uA"))
    # a weight update: every pot moves 1-6 taps, written one after another over SPI (~25 us each)
    new = np.clip(taps + rng.integers(-6, 7, 16), 0, 255)
    evs = [("pot", T_EV + k * 25e-6, k, int(new[k])) for k in range(16)]
    r = run(ph, taps, x, v0, evs, stop, tmax, **kw)
    tests.append(analyse(r, T_EV + 15 * 25e-6, "pot update (16 writes)"))
    return dict(seed=seed, temp=temp, diode_is=b.diodes[0].Is, taps=[int(v) for v in taps], tests=tests)


def main(n=20):
    rng = np.random.default_rng(7)
    boards = [board_cases(10000 + i, rng) for i in range(n)]
    json.dump(boards, open("results/transient_steps.json", "w"), indent=1)
    # summary: worst case over boards per test label
    summ = {}
    for bd in boards:
        for tst in bd["tests"]:
            s = summ.setdefault(tst["label"], {"settle_us": [[], [], []], "conv_err_uV": {}, "overshoot": {}, "rings": {}})
            for n_ in ADC:
                for j in range(3):
                    s["settle_us"][j].append(tst["settle_s"][n_][j] * 1e6)
                for d, e in tst["conv_err_uV"][n_].items():
                    s["conv_err_uV"].setdefault(d, []).append(abs(e))
            for o, (pct, mv, rg) in tst["opamps"].items():
                s["overshoot"].setdefault(o, []).append((pct, mv))
                s["rings"].setdefault(o, []).append(rg)
    out = {}
    for lab, s in summ.items():
        out[lab] = {
            "settle_us_max": {f"{bd * 1e6:g}uV": float(np.max(v)) for bd, v in zip(BANDS, s["settle_us"])},
            "settle_us_median": {f"{bd * 1e6:g}uV": float(np.median(v)) for bd, v in zip(BANDS, s["settle_us"])},
            "conv_err_uV_max": {d: float(np.max(v)) for d, v in s["conv_err_uV"].items()},
            "overshoot_max_pct": {o: max([p for p, _ in v if p is not None], default=None)
                                  for o, v in s["overshoot"].items()},
            "overshoot_max_mV": {o: float(max(m for _, m in v)) for o, v in s["overshoot"].items()},
            "rings_max": {o: int(np.max(v)) for o, v in s["rings"].items()},
        }
    json.dump(out, open("results/transient_steps_summary.json", "w"), indent=1)
    print(json.dumps(out, indent=1))


if __name__ == "__main__":
    main(int(sys.argv[1]) if len(sys.argv) > 1 else 20)
