"""EqProp XOR training as the Nano firmware would run it, against SimHardware.

This is the repo's algorithm (sim/eqprop/training.py: symmetric nudge, batch update in
conductance space, lr 5e-9, init uniform in G) with the changes hardware forces:
  * weights are integer taps; the firmware keeps a float conductance accumulator per weight
    and programs the nearest tap from the *nominal* tap->resistance table (it does not know
    each pot's real resistance);
  * node voltages come only from averaged ADS1115 readings of H1, H2, YP, YN; X1..X2C,
    V_LOW, V_HIGH are estimated from the divider ratios and the firmware's supply estimate;
  * the nudge is a DAC code; the gradient uses the *commanded* current;
  * prediction/error come from the measured free phase.

Nudge styles:
  'repo'  : I = beta * error (beta = 1 uA/V), as in training.py
  'fixed' : I = +/- i_fix (sign of error), gradient scaled by error/i_fix. Same estimator,
            but the nudge never shrinks below the DAC/ADC resolution as the error -> 0.
"""

from dataclasses import dataclass, field
import numpy as np

from .board import SRC, DST
from .hardware import SimHardware
from .parts import POT_RAB_NOM, N_TAPS

PATTERNS = [((0, 0), 0.0), ((0, 1), 0.3), ((1, 0), 0.3), ((1, 1), 0.0)]
DAC_V_PER_CODE = 2 * 2.048 / 4096        # nominal, gain = 2
PUMP_A_PER_V = 2e-6


def nominal_tap_resistance(tap, r_series=2490.0, rab=POT_RAB_NOM, rw=75.0):
    tail = rab * tap / N_TAPS
    shunt = rw * tail / (rw + tail) if tail > 0 else 0.0
    return r_series + rab - tail + shunt


NOM_R = np.array([nominal_tap_resistance(t) for t in range(N_TAPS + 1)])
NOM_G = 1.0 / NOM_R
G_MIN, G_MAX = NOM_G.min(), NOM_G.max()


def g_to_tap(g):
    """Nearest tap in conductance (NOM_G increases with tap)."""
    i = np.searchsorted(NOM_G, g)
    i = np.clip(i, 1, N_TAPS)
    lo, hi = NOM_G[i - 1], NOM_G[i]
    return np.where(np.abs(g - lo) <= np.abs(hi - g), i - 1, i)


@dataclass
class FirmwareConfig:
    nudge: str = "fixed"           # 'repo' or 'fixed'
    beta: float = 1e-6             # A/V for 'repo'
    i_fix: float = 0.5e-6          # A for 'fixed'
    i_max: float = 1.0e-6          # DAC kept within +/-0.5 V of zero
    lr: float = 5e-9
    n_avg: int = 8                 # conversions averaged per channel per phase
    max_epochs: int = 6000
    patience: int = 300            # epochs without a 1% relative loss improvement = stalled
    max_epochs_per_try: int = 3000
    loss_stop: float = 0.005
    calibrate_pump_zero: bool = True   # POST finds each DAC's zero-current code
    zero_cal_sigma_codes: float = 1.5  # residual error of that calibration
    vcc_est_sigma: float = 0.01        # firmware's supply estimate (Nano bandgap) relative error
    restarts: int = 0                  # re-initialize weights after a stall (simple ladder stand-in)
    ideal: bool = False                # repo-equivalent: continuous weights, true voltages, ideal current nudge
    seed: int = 0


@dataclass
class TrainOutcome:
    converged_fw: bool
    epochs: int
    loss_fw: float
    taps: np.ndarray
    zero_codes: tuple
    conversions: int
    spi_writes: int
    history: list = field(default_factory=list)
    restarts_used: int = 0


def true_zero_code(ph, ch, v_load=None):
    """DAC code whose pump current is closest to zero at a midrail load (what a good POST finds)."""
    v_load = ph.v["VMID_PUMP"] if v_load is None else v_load
    best, best_i = None, None
    for code in range(1800, 3300):
        c0, c1, _, _ = ph.pump_norton(ch, ph.dac_voltage(ch, code))
        i = abs(c0 + c1 * v_load)
        if best_i is None or i < best_i:
            best, best_i = code, i
    return best


def train(hw: SimHardware, cfg: FirmwareConfig, log_every=0):
    rng = np.random.default_rng(cfg.seed)
    ph = hw.ph
    # ---------------- power-on calibration the firmware can do
    if cfg.calibrate_pump_zero:
        za = true_zero_code(ph, "A") + int(round(rng.normal(0, cfg.zero_cal_sigma_codes)))
        zb = true_zero_code(ph, "B") + int(round(rng.normal(0, cfg.zero_cal_sigma_codes)))
    else:
        za = zb = int(round(2.5 / DAC_V_PER_CODE))   # assumes V_MID_PUMP = 2.500 V and ideal DAC
    vcc_est = ph.vcc * (1 + rng.normal(0, cfg.vcc_est_sigma))
    v_low_est, v_high_est = vcc_est * 8.2 / 41.2, vcc_est * 33.0 / 41.2

    def fixed_nodes(x):
        x1, x2 = x
        return {"VLOW": v_low_est, "VHIGH": v_high_est,
                "X1": v_high_est if x1 else v_low_est, "X1C": v_low_est if x1 else v_high_est,
                "X2": v_high_est if x2 else v_low_est, "X2C": v_low_est if x2 else v_high_est}

    def measure(x, code_a, code_b):
        if cfg.ideal:
            i = (code_a - za) * DAC_V_PER_CODE * PUMP_A_PER_V
            st = ph.solve(R=1.0 / G, x=x, inj=(i, -i))
            d = {k: st[k] for k in ("X1", "X1C", "X2", "X2C", "VLOW", "VHIGH", "H1", "H2", "YP", "YN")}
            return d
        hw.set_inputs(*x)
        hw.set_dac(code_a, code_b)
        m = hw.read_adc(cfg.n_avg)
        d = fixed_nodes(x)
        d.update(H1=m[0], H2=m[1], YP=m[2], YN=m[3])
        return d

    def init_weights():
        return rng.uniform(G_MIN, G_MAX, 16)

    G = init_weights()
    hw.set_taps(g_to_tap(G))
    best, stall, restarts, try_epochs = np.inf, 0, 0, 0
    history = []
    loss = np.inf
    for epoch in range(cfg.max_epochs):
        grad = np.zeros(16)
        loss = 0.0
        preds = []
        for x, target in PATTERNS:
            free = measure(x, za, zb)
            pred = free["YP"] - free["YN"]
            preds.append(pred)
            err = target - pred
            loss += 0.5 * err * err
            if cfg.nudge == "repo":
                i_cmd = cfg.beta * err
            else:
                i_cmd = cfg.i_fix * np.sign(err) if err != 0 else 0.0
            i_cmd = float(np.clip(i_cmd, -cfg.i_max, cfg.i_max))
            dcode = i_cmd / PUMP_A_PER_V / DAC_V_PER_CODE
            if not cfg.ideal:
                dcode = int(round(dcode))
            if dcode == 0:
                continue          # nudge below one DAC step: no usable gradient for this pattern
            i_used = dcode * DAC_V_PER_CODE * PUMP_A_PER_V
            vp = measure(x, za + dcode, zb - dcode)
            vn = measure(x, za - dcode, zb + dcode)
            for k in range(16):
                dp = vp[SRC[k]] - vp[DST[k]]
                dn = vn[SRC[k]] - vn[DST[k]]
                # (dv+^2 - dv-^2) / (4 beta), with beta = i_used / err
                grad[k] += (dp * dp - dn * dn) * err / (4.0 * i_used)
        G = np.clip(G - cfg.lr * grad, G_MIN, G_MAX)
        if not cfg.ideal:
            hw.set_taps(g_to_tap(G))
        if log_every and epoch % log_every == 0:
            history.append((epoch, loss, preds))
        if loss < cfg.loss_stop:
            out = TrainOutcome(True, epoch + 1, loss, hw.taps.copy(), (za, zb), hw.conversions,
                               hw.spi_writes, history, restarts)
            out.G = G
            return out
        if loss < best * 0.99:
            best, stall = loss, 0
        else:
            stall += 1
        try_epochs += 1
        if stall >= cfg.patience or try_epochs >= cfg.max_epochs_per_try:
            if restarts < cfg.restarts:
                restarts += 1
                G = init_weights()
                if not cfg.ideal:
                    hw.set_taps(g_to_tap(G))
                best, stall, try_epochs = np.inf, 0, 0
                continue
            break
    out = TrainOutcome(False, epoch + 1, loss, hw.taps.copy(), (za, zb), hw.conversions,
                       hw.spi_writes, history, restarts)
    out.G = G
    return out


def evaluate(ph, taps, zero_codes, margin=0.0, patterns=PATTERNS):
    """Noise-free truth for trained taps: predictions and what the LEDs show.
    patterns: the function to judge them against (inputs and target volts), XOR by default."""
    va = ph.dac_voltage("A", zero_codes[0])
    vb = ph.dac_voltage("B", zero_codes[1])
    preds, leds, ok = [], [], True
    for x, target in patterns:
        st = ph.solve(taps, x, vdac=(va, vb))
        preds.append(st["YP"] - st["YN"])
        cls = ph.led_class(st, margin)
        leds.append(cls)
        if cls != (1 if target > 0.15 else 0):
            ok = False
    up, dn = ph.thresholds()
    return dict(preds=preds, leds=leds, ok=ok,
                thr_up=up - ph.v["VMID_PUMP"], thr_dn=dn - ph.v["VMID_PUMP"])
