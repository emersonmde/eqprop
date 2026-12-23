"""Slow supply effects seen by the firmware's EqProp phases.

The analog core settles in well under a millisecond (step_tests.py). The slow part is the
supply: every change in board current (the Nano's L LED, the green LED pair, I2C pull-ups and
the ADS1115 during reads) moves +5 V through the USB path resistance, and the three reference
dividers follow through their 1 uF filters (tau ~4-6 ms). The whole network is ratiometric, so
H1, H2, YP and YN follow too. The firmware treats the input terminal voltages as constants, so
for the 12 weights that touch an input or bias terminal, any difference in that drift between the
+ and - phase reads lands in (dp - dn), next to the real nudge signal.

Method (small-signal, linear in the load current):
 1. ngspice: response of each ADC node to a 1 mA load step, per sampled board (DA included).
 2. Firmware timeline of one epoch (firmware lib/eqprop_core/src/trainer_impl.h, read only):
    per sample: L LED set to the expected value -> inputs + pumps 0 -> settle -> read YP, YN
    (navg each) -> pumps +nudge -> settle -> read H1, H2, YP, YN -> pumps -nudge -> settle ->
    read all four. Each conversion: I2C config write, ADS1115 converting 1.16 ms, delay 2 ms,
    poll, read. Epoch end: 16 pot writes.
 3. Superpose the load steps of three epochs, average each node over its conversion windows,
    and take (+ phase) - (- phase) per hidden node and sample: the bias in (dp - dn).
 4. Compare with the nudge signal |H(+1 uA) - H(-1 uA)| from the DC model on the same board,
    weights and sample.
Usage: python3 -m transient.supply_tails [n_boards]   (from sim/realistic)
"""

import json
import sys

import numpy as np

from board_model.parts import sample_board
from board_model.board import BoardPhysics
from board_model.firmware_model import true_zero_code, PATTERNS
from transient.tran_netlist import run
from transient import parts_ac as A

NODES = ["h1adc", "h2adc", "ypadc", "ynadc"]
EXPECT = [0, 1, 1, 0]                     # XOR samples 00, 01, 10, 11 (board_xor_revb1.py)
T_I2C_CFG = 0.09e-3                        # 4 bytes at 400 kHz
T_I2C_POLL = 0.07e-3
T_I2C_READ = 0.12e-3
T_CONV_CYCLE = 2.35e-3                     # write, delay(2), poll, read (firmware at 860 SPS)
I_BUS = I_I2C = A.I_I2C_PULLUP             # SDA+SCL together ~half low on average -> ~1 line
I_ADC = A.ADC_I_ACTIVE


def step_response(ph, taps, x, vdac0):
    """Node deviation per (A of load step x ohm of supply path) vs time, from ngspice."""
    r = run(ph, taps, x, vdac0, [("load", 1e-3, 1e-3)], 1.0, 0.5e-3, r_supply=1.5, da=True)
    t = r["t"]
    base = {n: np.interp(0.9e-3, t, r[n]) for n in NODES}
    m = t >= 1e-3
    tt = t[m] - 1e-3
    return tt, {n: (r[n][m] - base[n]) / (1e-3 * 1.5) for n in NODES}


class Timeline:
    """Load steps (t, dI) and conversion windows (node, sample, phase, t0) for the firmware."""

    def __init__(self, settle, navg, i_led, green=None):
        self.steps, self.reads = [], []
        t, led = 0.0, 0
        for ep in range(3):
            for i in range(4):
                if EXPECT[i] != led:                    # onSample: L LED shows the expected value
                    self.steps.append((t, i_led if EXPECT[i] else -i_led))
                    led = EXPECT[i]
                t += 0.05e-3                            # inputs + DAC writes over SPI
                t += settle
                t = self._reads(t, ["ypadc", "ynadc"], navg, ep, i, "free")
                if green is not None and green[0] == i:  # PRED crosses the threshold with the nudge
                    self.steps.append((t, green[1]))
                t += 0.03e-3 + settle
                t = self._reads(t, NODES, navg, ep, i, "+")
                if green is not None and green[0] == i:
                    self.steps.append((t, -green[1]))
                t += 0.03e-3 + settle
                t = self._reads(t, NODES, navg, ep, i, "-")
            t += 0.6e-3                                 # writeTaps: 16 SPI writes
        self.t_end = t

    def _reads(self, t, nodes, navg, ep, i, phase):
        for n in nodes:
            for _ in range(navg):
                # I2C config write, conversion (ADS1115 on), poll, read back
                self.steps += [(t, I_I2C), (t + T_I2C_CFG, -I_I2C), (t + T_I2C_CFG, I_ADC),
                               (t + T_I2C_CFG + A.ADC_TCONV, -I_ADC),
                               (t + 2.0e-3, I_I2C), (t + 2.0e-3 + T_I2C_POLL, -I_I2C),
                               (t + 2.1e-3, I_I2C), (t + 2.1e-3 + T_I2C_READ, -I_I2C)]
                self.reads.append((n, ep, i, phase, t + T_I2C_CFG))
                t += T_CONV_CYCLE
        return t


def drift_at_reads(tl, tt, resp, r_supply, which="all"):
    """Mean node deviation over each conversion window from all load steps (superposition)."""
    steps = tl.steps
    if which == "led":
        steps = [s for s in steps if abs(abs(s[1]) - I_I2C) > 1e-9 and abs(abs(s[1]) - I_ADC) > 1e-9]
    elif which == "bus":
        steps = [s for s in steps if abs(abs(s[1]) - I_I2C) < 1e-9 or abs(abs(s[1]) - I_ADC) < 1e-9]
    ts = np.array([s[0] for s in steps])
    di = np.array([s[1] for s in steps])
    out = {}
    sub = np.linspace(0, A.ADC_TCONV, 12)
    for (n, ep, i, ph, t0) in tl.reads:
        if ep != 2:
            continue
        tq = t0 + sub
        dt = tq[None, :] - ts[:, None]
        v = np.where(dt > 0, np.interp(np.clip(dt, 0, None), tt, resp[n]), 0.0)
        out.setdefault((n, i, ph), []).append(float(np.mean(di @ v) * r_supply))
    return {k: float(np.mean(v)) for k, v in out.items()}


def phase_bias(dr):
    """(+ phase) - (- phase) drift per hidden node and sample, volts."""
    return {(n, i): dr[(n, i, "+")] - dr[(n, i, "-")] for n in ("h1adc", "h2adc") for i in range(4)}


def nudge_signal(ph, taps, za, zb, nudge=1e-6):
    dc = int(round(nudge / 2e-6 / 1e-3))
    out = {}
    for i in range(4):
        x = PATTERNS[i][0]
        sp = ph.solve(taps, x, vdac=(ph.dac_voltage("A", za + dc), ph.dac_voltage("B", zb - dc)))
        sn = ph.solve(taps, x, vdac=(ph.dac_voltage("A", za - dc), ph.dac_voltage("B", zb + dc)))
        for n in ("H1", "H2"):
            out[(n.lower() + "adc", i)] = abs(sp[n] - sn[n])
    return out


SETTLES = (2e-3, 5e-3, 14e-3, 30e-3)
NAVGS = (4, 8)


def main(n_boards=12):
    rng = np.random.default_rng(11)
    rows = []
    for s in range(n_boards):
        seed = 20000 + s
        b = sample_board(seed)
        temp = float(rng.uniform(0, 40))
        ph = BoardPhysics(b, temp, b.vcc)
        # mid-range start weights, like the firmware's init (middle fifth of conductance)
        taps = rng.integers(90, 170, 16)
        za, zb = true_zero_code(ph, "A"), true_zero_code(ph, "B")
        v0 = (ph.dac_voltage("A", za), ph.dac_voltage("B", zb))
        tt, resp = step_response(ph, taps, (0, 1), v0)
        sig = nudge_signal(ph, taps, za, zb)
        # one green LED flip per epoch on sample 1, as when PRED sits near the threshold
        for settle in SETTLES:
            for navg in NAVGS:
                for i_led in A.I_L_LED_RANGE + (6e-3,):
                    for rs in A.R_SUPPLY_RANGE + (1.5,):
                        tl = Timeline(settle, navg, i_led)
                        for which in ("all", "led", "bus"):
                            pb = phase_bias(drift_at_reads(tl, tt, resp, rs, which))
                            for (n, i), v in pb.items():
                                rows.append(dict(seed=seed, temp=temp, settle_ms=settle * 1e3, navg=navg,
                                                 i_led_mA=i_led * 1e3, r_supply=rs, source=which,
                                                 node=n, sample=i, bias_uV=v * 1e6,
                                                 signal_uV=sig[(n, i)] * 1e6))
                tl = Timeline(settle, 4, 6e-3, green=(1, A.I_GREEN * A.GREEN_MISMATCH))
                tl0 = Timeline(settle, 4, 6e-3)
                d1 = phase_bias(drift_at_reads(tl, tt, resp, 1.5))
                d0 = phase_bias(drift_at_reads(tl0, tt, resp, 1.5))
                for n in ("h1adc", "h2adc"):
                    rows.append(dict(seed=seed, temp=temp, settle_ms=settle * 1e3, navg=4, i_led_mA=6.0,
                                     r_supply=1.5, source="green_flip", node=n, sample=1,
                                     bias_uV=(d1[(n, 1)] - d0[(n, 1)]) * 1e6,
                                     signal_uV=sig[(n, 1)] * 1e6))
        print("board", seed, "done", flush=True)
    json.dump(rows, open("results/transient_supply_rows.json", "w"))
    summ = summarize(rows)
    json.dump(summ, open("results/transient_supply_summary.json", "w"), indent=1)
    print(json.dumps(summ, indent=1))


def summarize(rows):
    def stats(sel):
        b = np.array([abs(r["bias_uV"]) for r in sel])
        q = np.array([abs(r["bias_uV"]) / max(r["signal_uV"], 1e-3) for r in sel])
        return dict(n=len(sel), bias_med_uV=float(np.median(b)), bias_p90_uV=float(np.percentile(b, 90)),
                    bias_max_uV=float(np.max(b)), ratio_med=float(np.median(q)),
                    ratio_p90=float(np.percentile(q, 90)), frac_ratio_over_10pct=float(np.mean(q > 0.1)))
    out = {}
    for settle in SETTLES:
        for navg in NAVGS:
            key = f"settle {settle * 1e3:g} ms, navg {navg}"
            sel = [r for r in rows if r["settle_ms"] == settle * 1e3 and r["navg"] == navg]
            out[key] = {
                "L LED 6 mA, 1.5 ohm (typical)": stats([r for r in sel if r["source"] == "all" and r["i_led_mA"] == 6 and r["r_supply"] == 1.5]),
                "L LED 9 mA, 3 ohm (worst)": stats([r for r in sel if r["source"] == "all" and r["i_led_mA"] == 9 and r["r_supply"] == 3.0]),
                "I2C + ADC load only, 1.5 ohm": stats([r for r in sel if r["source"] == "bus" and r["i_led_mA"] == 6 and r["r_supply"] == 1.5]),
            }
            g = [r for r in rows if r["settle_ms"] == settle * 1e3 and r["source"] == "green_flip"]
            if navg == 4 and g:
                out[key]["green LED flips between + and - (70 uA, 1.5 ohm)"] = stats(g)
    return out


if __name__ == "__main__":
    main(int(sys.argv[1]) if len(sys.argv) > 1 else 12)
