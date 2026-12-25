"""Firmware in the loop: the Nano firmware's own code against the realistic board model.

build/libfwsim.so (build.sh) holds the repo's firmware core, unchanged, and a HAL that
speaks the MCP4251 / MCP4822 / ADS1115 protocols and charges each call its real time on the
Nano. Every ADS1115 conversion calls back here with its time window; this module answers with
the code the real ADC would give:

  analog   DC model (board_model/board.py, the sampled board at its temperature and supply),
           solved for the taps, DAC codes and input bits the firmware set.
  settling every change approaches its new state exponentially (tau ~18 us per board, from
           the Step tests: 1 uV within 0.25 ms); the conversion averages its window.
  supply   the Nano's L LED (3-9 mA) and the green LED pair's current mismatch (+-70 uA when
           the comparator flips) load +5 V through the USB path (0.8-3 ohm); the nodes follow
           through the reference filters (ngspice step response, fwsim/supply_response.py).
  noise    as board_model/hardware.py: ADS1115 noise at 860 SPS, supply white noise
           and per-phase drift, buffer offsets, ADC offset and gain error.

Each board is the same sampled board, temperature and supply as board i of mc_train.py, so
results pair with the Python trainer's runs (mc_train.py real_fixed).

Usage (from sim/realistic):
  python3 -m fwsim.run [n_boards] [first] [out.json] [--temp=C] [--noiseless] [--no-sel]
                      [--supply-white=V] [--function=XOR|AND|OR|NAND]
  --no-sel leaves out the current the Nano draws driving MUX_A/B against SW1/SW2 (README part 4).
  --function sets SW1/SW2 to the positions that pick that function (default XOR, both 0). The
  firmware reads the function off the switches itself; results are judged against FUNCTIONS below.
"""

import ctypes as C
import json
import math
import os
import sys
import time
from multiprocessing import Pool

import numpy as np

from board_model.parts import sample_board, ADC_NOISE_860SPS
from board_model.hardware import SimHardware
from board_model.board import BoardPhysics
from board_model.firmware_model import evaluate, true_zero_code

HERE = os.path.dirname(os.path.abspath(__file__))
from fwsim.build import LIB, ensure_built  # noqa: E402
FSR = [6.144, 4.096, 2.048, 1.024, 0.512, 0.256, 0.256, 0.256]
NODE_KEYS = ("H1", "H2", "YP", "YN")
# What the firmware should train for each position of (SW1, SW2), written out here so that the
# firmware's own tables aren't their own judge.
FUNCTIONS = {(0, 0): ("XOR", lambda a, b: a ^ b), (1, 1): ("AND", lambda a, b: a & b),
             (1, 0): ("OR", lambda a, b: a | b), (0, 1): ("NAND", lambda a, b: 1 - (a & b))}
DIFF = {0: (0, 1), 1: (0, 3), 2: (1, 3), 3: (2, 3)}


def patterns_for(sw):
    """(inputs, target volts) for the function the switches pick, in the firmware's case order."""
    fn = FUNCTIONS[tuple(sw)][1]
    return [((a, b), 0.3 * fn(a, b)) for a in (0, 1) for b in (0, 1)]


class FwState(C.Structure):
    _fields_ = [("t_us", C.c_double), ("t_change_us", C.c_double), ("taps", C.c_uint16 * 16),
                ("dac_code", C.c_uint16 * 2), ("dac_active", C.c_uint8 * 2), ("driven", C.c_uint8),
                ("x1", C.c_uint8), ("x2", C.c_uint8), ("sw1", C.c_uint8), ("sw2", C.c_uint8),
                ("led", C.c_uint8)]


class FwConfig(C.Structure):
    _fields_ = [("ads_clock", C.c_double), ("press_at_ms", C.c_double), ("press_ms", C.c_double),
                ("max_epochs", C.c_uint32), ("sw1", C.c_int), ("sw2", C.c_int)]


class FwResult(C.Structure):
    _fields_ = [("post_passed", C.c_int), ("post_first_fail", C.c_int), ("post_fail_mask", C.c_int),
                ("post_warn_mask", C.c_int), ("post_warn_count", C.c_int), ("post_skip_mask", C.c_int),
                ("rail_mv", C.c_int), ("rail_nodes_mv", C.c_int), ("dac_zero", C.c_int * 2),
                ("dac_zero_measured", C.c_int * 2), ("pump_swing_uv", C.c_int * 2),
                ("settle_ms", C.c_int), ("navg", C.c_int), ("nudge_na", C.c_int), ("noise_uv", C.c_int),
                ("codes_per_ua", C.c_int * 2), ("rail_uv", C.c_int), ("t_boot_done_us", C.c_double),
                ("t_train_start_us", C.c_double), ("t_end_us", C.c_double), ("taps", C.c_int * 16),
                ("conversions", C.c_int), ("spi_writes", C.c_int), ("eeprom_writes", C.c_int)]


CONVERT = C.CFUNCTYPE(C.c_int, C.c_int, C.c_int, C.c_double, C.c_double)
SENSE = C.CFUNCTYPE(C.c_int, C.c_int)
BANDGAP = C.CFUNCTYPE(C.c_int)
LEDCB = C.CFUNCTYPE(None, C.c_double, C.c_int)
LINE = C.CFUNCTYPE(None, C.c_double, C.c_char_p)
GSNAP = C.CFUNCTYPE(None, C.c_double, C.POINTER(C.c_float), C.c_int)

_SUP = None


def supply_response():
    global _SUP
    if _SUP is None:
        z = np.load(os.path.join(HERE, "..", "results", "fwsim_supply_step.npz"))
        _SUP = (z["tt"], z["resp"])
    return _SUP


def board_setup(i):
    """Board i exactly as mc_train.board_for(i, real_fixed): same parts, temperature, supply."""
    b = sample_board(10_000 + i)
    rng = np.random.default_rng(20_000 + i)
    temp = rng.uniform(0, 40)
    return b, temp, b.vcc


class AnalogBoard:
    """Answers the bridge's ADC, sense and bandgap calls for one simulated board."""

    def __init__(self, i, temp=None, vcc=None, noise=True, supply=True, settle=True, log_conv=False,
                 board=None, extras=None, sel_current=True):
        b, t0, v0 = board_setup(i) if board is None else (board, 25.0 if temp is None else temp, board.vcc)
        temp = t0 if temp is None else temp
        vcc = v0 if vcc is None else vcc
        kw = {} if noise else dict(adc_noise=0.0, supply_white=0.0, supply_drift=0.0)
        self.hw = SimHardware(b, temp, vcc, seed=i, **kw)   # its noise rng and drift
        self.ph = self.hw.ph
        self.b, self.temp, self.vcc = b, temp, vcc
        r = np.random.default_rng(50_000 + i)                 # timing/supply extras, own stream
        self.i_led = r.uniform(3e-3, 9e-3)
        self.r_sup = r.uniform(0.8, 3.0)
        self.i_green = 70e-6 * (1 if r.random() < 0.5 else -1)
        self.tau = 18e-6 * r.uniform(0.8, 1.25)
        self.bandgap_v = float(np.clip(r.normal(1.1, 0.02), 1.0, 1.2))
        self.nano_off = r.normal(0, 1.0)
        self.ads_clock = r.uniform(0.9, 1.1)
        for k, v in (extras or {}).items():      # board-specific overrides (e.g. board1.py)
            if k in ("adc_noise", "supply_white", "supply_drift"):
                setattr(self.hw, k, v if noise else 0.0)
            else:
                setattr(self, k, v)
        self.sel_current = sel_current            # MUX_A/B fight current through R_SW1/R_SW2 (10k)
        self.n_sel = 0
        self.noise, self.supply, self.settle_on = noise, supply, settle
        self.tt, self.resp = supply_response()
        self.loads = []          # (t_s, dI) recent load steps
        self.load_static = 0.0   # sum of old steps (settled)
        self.state = None        # FwState view
        self.cache = {}
        self.key = None
        self.target = None
        self.prev = None
        self.tc = 0.0
        self.comp = 0
        self.green_flips = 0
        self.log_conv = log_conv
        self.conv_log = []
        self.lines = []
        self.gsnaps = []
        self.error = None
        self.n_conv = 0

    # ---------------------------------------------------------- state
    def _key(self):
        s = self.state
        return (tuple(s.taps), s.dac_code[0], s.dac_code[1], s.dac_active[0], s.dac_active[1], s.x1, s.x2)

    def _solve(self, key):
        st = self.cache.get(key)
        if st is None:
            taps = np.array(key[0])
            va = self.ph.dac_voltage("A", key[1]) if key[3] else 0.0
            vb = self.ph.dac_voltage("B", key[2]) if key[4] else 0.0
            full = self.ph.solve(taps, (key[5], key[6]), vdac=(va, vb))
            st = (np.array([full[n] for n in NODE_KEYS]), self.ph.pred_voltage(full),
                  {k: full[k] for k in ("X1", "X2")})
            if len(self.cache) > 4000:
                self.cache.clear()
            self.cache[key] = st
        return st

    def _node_at(self, t):
        """Node voltages (true, no supply effect) at time t on the present trajectory."""
        if self.prev is None or not self.settle_on:
            return self.target
        return self.target + (self.prev - self.target) * math.exp(-max(t - self.tc, 0.0) / self.tau)

    def _update(self):
        key = self._key()
        if key == self.key:
            return
        tc = self.state.t_change_us * 1e-6
        prev = self._node_at(tc) if self.target is not None else None
        nodes, pred, _ = self._solve(key)
        self.key, self.target, self.prev, self.tc = key, nodes, prev, tc
        # a new phase: the supply drifts a little 
        if self.hw.supply_drift:
            self.hw._drift += self.hw.rng.normal(0, self.hw.supply_drift)
        # comparator with hysteresis drives the green LED pair; their mismatch loads +5 V
        up, dn = self.ph.thresholds()
        new = 1 if pred > up else 0 if pred < dn else self.comp
        if new != self.comp:
            self.green_flips += 1
            self._load(tc, self.i_green if new else -self.i_green)
        self.comp = new

    def _load(self, t, di):
        if self.supply:
            self.loads.append((t, di))

    def _supply_dev(self, t):
        """Node deviation from all load steps (superposition of the step response), volts x4."""
        if not self.loads:
            return self.load_static * self.resp[:, -1] * self.r_sup
        # fold steps older than the response's span into the static part
        keep = []
        for (ts, di) in self.loads:
            if t - ts > self.tt[-1]:
                self.load_static += di
            else:
                keep.append((ts, di))
        self.loads = keep
        dev = self.load_static * self.resp[:, -1]
        for ts, di in keep:
            dt = t - ts
            if dt > 0:
                dev = dev + di * np.array([np.interp(dt, self.tt, r) for r in self.resp])
        return dev * self.r_sup

    # ---------------------------------------------------------- callbacks
    def convert(self, mux, pga, t0_us, t1_us):
        try:
            self._update()
            t0, t1 = t0_us * 1e-6, t1_us * 1e-6
            # mean of the settling exponential over the conversion window
            if self.prev is not None and self.settle_on:
                a, b2 = (t0 - self.tc) / self.tau, (t1 - self.tc) / self.tau
                f = self.tau / (t1 - t0) * (math.exp(-max(a, 0)) - math.exp(-max(b2, 0)))
                v = self.target + (self.prev - self.target) * f
            else:
                v = self.target
            if self.supply:
                v = v + 0.5 * (self._supply_dev(t0) + self._supply_dev(t1))
            hw, b = self.hw, self.b
            dsup = hw._drift + (hw.rng.normal(0, hw.supply_white) if hw.supply_white else 0.0)
            vb = [v[k] * (1 + dsup / self.vcc) + b.buf_vos[n] for k, n in enumerate(NODE_KEYS)]
            if mux >= 4:
                vin = vb[mux - 4]
            else:
                p, q = DIFF[mux]
                vin = vb[p] - vb[q]
            vin += b.adc["offset"]
            if hw.adc_noise:
                vin += hw.rng.normal(0, hw.adc_noise)
            lsb = FSR[pga] / 32768.0
            code = int(min(32767, max(-32768, round(vin * (1 + b.adc["gain"]) / lsb))))
            self.n_conv += 1
            if self.log_conv:
                s = self.state
                self.conv_log.append((t0_us, mux, code, s.dac_code[0], s.dac_code[1], s.x1, s.x2))
            return code
        except Exception as e:  # never let an exception vanish inside a C callback
            self.error = repr(e)
            return 0

    def sense(self, which):
        try:
            self._update()
            _, _, xs = self._solve(self._key())
            v = xs["X2" if which else "X1"]
            noise = self.hw.rng.normal(0, 0.3) if self.noise else 0.0
            return int(min(1023, max(0, round(v / self.vcc * 1023 + self.nano_off + noise))))
        except Exception as e:
            self.error = repr(e)
            return 0

    def bandgap(self):
        noise = self.hw.rng.normal(0, 0.3) if self.noise else 0.0
        return int(round(self.bandgap_v * 1023 / self.vcc + noise))

    def sel(self, t_us, n):
        if self.sel_current:
            self._load(t_us * 1e-6, (n - self.n_sel) * self.vcc / 10e3)
        self.n_sel = n

    def led(self, t_us, on):
        self._load(t_us * 1e-6, self.i_led if on else -self.i_led)

    def line(self, t_us, s):
        self.lines.append((t_us * 1e-6, s.decode()))

    def gsnap(self, t_us, g, n):
        self.gsnaps.append((t_us * 1e-6, np.ctypeslib.as_array(g, shape=(n,)).copy()))


def run_board(i, temp=None, vcc=None, noise=True, supply=True, settle=True, log_conv=False,
              max_epochs=0, sw=(0, 0), keep_lines=False, board=None, extras=None, sel_current=True,
              return_board=False):
    lib = C.CDLL(ensure_built())
    lib.fw_state.restype = C.POINTER(FwState)
    ab = AnalogBoard(i, temp, vcc, noise, supply, settle, log_conv, board, extras, sel_current)
    ab._selcb = LEDCB(ab.sel)          # keep the ctypes callback alive
    lib.fw_set_selcb(ab._selcb)
    ab.state = lib.fw_state().contents
    cbs = (CONVERT(ab.convert), SENSE(ab.sense), BANDGAP(ab.bandgap), LEDCB(ab.led),
           LINE(ab.line), GSNAP(ab.gsnap))
    cfg = FwConfig(ads_clock=ab.ads_clock, press_at_ms=500.0, press_ms=150.0,
                   max_epochs=max_epochs, sw1=sw[0], sw2=sw[1])
    res = FwResult()
    t0 = time.time()
    rc = lib.fw_run(C.byref(cfg), *cbs, C.byref(res))
    secs = time.time() - t0
    if ab.error:
        raise RuntimeError(f"board {i}: callback error {ab.error}")
    out = summarize(i, ab, res, rc, secs, keep_lines, sw)
    return (out, ab) if return_board else out


def parse_lines(lines):
    post, cal, epochs, restarts, done = [], {}, [], [], None
    t_mode = t_cases = t_done = None
    for t, s in lines:
        f = s.split(",")
        if f[0] == "POST":
            post.append(s)
        elif f[0] == "CAL":
            cal[f[1]] = int(f[2])
        elif f[0] == "EPOCH":
            epochs.append((t, s))
        elif s.startswith("TRAIN,restart"):
            restarts.append((t, int(f[2])))
        elif s.startswith("TRAIN,done"):
            done, t_done = s, t
        elif s == "MODE,training" and t_mode is None:
            t_mode = t
        elif f[0] == "CASES" and t_cases is None:
            t_cases = t
    return post, cal, epochs, restarts, done, t_mode, t_cases, t_done


def summarize(i, ab, res, rc, secs, keep_lines, sw=(0, 0)):
    post, cal, epochs, restarts, done, t_mode, t_cases, t_done = parse_lines(ab.lines)
    ph = ab.ph
    out = dict(i=i, temp=ab.temp, vcc=ab.vcc, rc=rc, sim_secs=secs,
               i_led_ma=ab.i_led * 1e3, r_supply=ab.r_sup, ads_clock=ab.ads_clock,
               bandgap_v=ab.bandgap_v,
               post_passed=bool(res.post_passed), post_first_fail=res.post_first_fail,
               post_fail_mask=res.post_fail_mask, post_warn_mask=res.post_warn_mask,
               post_warn_count=res.post_warn_count, post_skip_mask=res.post_skip_mask,
               post_bad=[s for s in post if s.endswith(("WARN", "FAIL"))],
               rail_mv=res.rail_mv, rail_nodes_mv=res.rail_nodes_mv,
               dac_zero=list(res.dac_zero), dac_zero_measured=list(res.dac_zero_measured),
               pump_swing_uv=list(res.pump_swing_uv),
               t_boot_s=res.t_boot_done_us * 1e-6, conversions=res.conversions,
               spi_writes=res.spi_writes, eeprom_writes=res.eeprom_writes, green_flips=ab.green_flips)
    # truth for the POST's measured pump zero: current it leaves flowing (nA) at a midrail load
    za_true, zb_true = true_zero_code(ph, "A"), true_zero_code(ph, "B")
    out["dac_zero_true"] = [za_true, zb_true]
    out["post_lines"] = post
    if not res.post_passed:
        return out
    out.update(cal=cal, settle_ms=res.settle_ms, navg=res.navg, nudge_na=res.nudge_na,
               noise_uv=res.noise_uv, codes_per_ua=list(res.codes_per_ua), rail_uv=res.rail_uv,
               epochs=len(epochs), restarts=len(restarts), done=done,
               restart_at=[int(s.split(",")[2]) for _, s in ab.lines if s.startswith("TRAIN,restart")])
    patterns = patterns_for(sw)
    out["function"] = next((s.split(",")[1] for _, s in ab.lines if s.startswith("FUNCTION,")), None)
    out["function_ok"] = out["function"] == FUNCTIONS[tuple(sw)][0]
    fw_pass = bool(done and ",PASS" in done)
    out["fw_pass"] = fw_pass
    out["fw_result"] = done.split(",")[3] if done else None
    # timings (board time)
    if t_mode is not None and t_cases is not None:
        out["t_calibrate_s"] = t_cases - t_mode
    if t_cases is not None and t_done is not None:
        out["t_train_s"] = t_done - t_cases
        out["s_per_epoch"] = (t_done - t_cases) / max(1, len(epochs))
    out["t_total_s"] = res.t_end_us * 1e-6
    # truth: what the LEDs show with the final taps, pumps at the firmware's zero codes
    taps = np.array(list(res.taps))
    ev = evaluate(ph, taps, (res.dac_zero[0], res.dac_zero[1]), patterns=patterns)
    out["true_ok"] = bool(ev["ok"])
    out["true_preds_mv"] = [round(p * 1e3, 1) for p in ev["preds"]]
    up, dn = ev["thr_up"], ev["thr_dn"]
    m = [(p - up) if t > 0.15 else (dn - p) for p, (_, t) in zip(ev["preds"], patterns)]
    out["true_margin_mv"] = round(min(m) * 1e3, 1)
    out["thr_up_mv"], out["thr_dn_mv"] = round(up * 1e3, 1), round(dn * 1e3, 1)
    # last measured epoch's predictions (what the firmware believed)
    if epochs:
        f = epochs[-1][1].split(",")
        out["fw_last_preds_mv"] = [float(f[6 + 2 * k]) for k in range(4)]
    out["taps"] = [int(t) for t in taps]
    drift = {}
    for dT in (-10, 10):
        ph2 = BoardPhysics(ab.b, ab.temp + dT, ab.vcc)
        drift[f"T{dT:+d}"] = bool(evaluate(ph2, taps, (res.dac_zero[0], res.dac_zero[1]), patterns=patterns)["ok"])
    out["drift_ok"] = drift
    if keep_lines:
        out["lines"] = ab.lines
    return out


def _one(args):
    i, kw = args
    try:
        return run_board(i, **kw)
    except Exception as e:
        return dict(i=i, error=repr(e))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    n = int(args[0]) if args else 36
    first = int(args[1]) if len(args) > 1 else 0
    outp = args[2] if len(args) > 2 else "results/fwsim_mc.json"
    kw = {}
    for a in sys.argv[1:]:
        if a.startswith("--temp="):
            kw["temp"] = float(a.split("=")[1])
        if a == "--noiseless":
            kw["noise"] = False
        if a == "--no-sel":   # leave out the MUX_A/B fight current (part 3's model)
            kw["sel_current"] = False
        if a.startswith("--function="):
            kw["sw"] = next(sw for sw, (name, _) in FUNCTIONS.items() if name == a.split("=")[1].upper())
        if a.startswith("--supply-white="):   # volts rms per conversion (default 0.3e-3)
            kw["extras"] = dict(kw.get("extras", {}), supply_white=float(a.split("=")[1]))
    t0 = time.time()
    with Pool(4) as pool:
        res = pool.map(_one, [(i, kw) for i in range(first, first + n)], chunksize=1)
    json.dump(dict(n=n, first=first, wall_s=time.time() - t0, runs=res), open(outp, "w"), indent=1,
              default=float)
    for r in res:
        if "error" in r:
            print(r["i"], "ERROR", r["error"])
            continue
        print(r["i"], f"{r['temp']:.0f}C post={'pass' if r['post_passed'] else 'FAIL'} warn={r['post_warn_count']}",
              f"settle={r.get('settle_ms')} navg={r.get('navg')} nudge={r.get('nudge_na')}",
              f"{r.get('function')} epochs={r.get('epochs')} restarts={r.get('restarts')} fw={r.get('fw_result')} true={r.get('true_ok')}",
              f"train={r.get('t_train_s', 0):.0f}s")


if __name__ == "__main__":
    main()
