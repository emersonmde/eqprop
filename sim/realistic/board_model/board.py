"""DC equilibrium of one simulated Rev B.1 board.

Circuit (from cad/eqprop-xor/design-manifest.json):
  * V_LOW / V_HIGH / V_MID: 0.1% dividers off +5V, each buffered by its own TLV9064 channel
    (V_MID_H1, V_MID_H2, V_MID_PUMP are three separate buffers with independent offsets).
  * X1, X1_COMP, X2, X2_COMP: TMUX1133 outputs, each a switch (Ron) from buffered V_LOW/V_HIGH.
  * 16 weights: 2.49k 1% thick-film in series with an MCP4251-104 pot (W tied to B).
  * H1, H2: antiparallel BAT42W pairs to V_MID_H1 / V_MID_H2.
  * YP, YN: driven by U15A/U15B five-resistor Howland pumps from MCP4822 DAC A/B.
  * ADC path: U17 buffers -> 100R/1nF -> ADS1115 (offsets only matter at DC).
  * PRED = V_MID_PUMP + YP_BUF - YN_BUF (U1C, 4 x 100k 0.1%) -> TLV3202 with hysteresis -> LEDs.

Free nodes solved here: X1, X1C, X2, X2C, H1, H2, YP, YN. Everything except the four diodes
is linear, so the solver eliminates the linear part exactly and runs a damped 2-D Newton on
(H1, H2). Diodes include series resistance (Wright-omega closed form) and the SPICE
temperature law, so results match ngspice with the same element values (see spice_check/).
"""

import numpy as np
from scipy.special import wrightomega

from .parts import (K_B_Q, OPAMP_AOL, OPAMP_SWING, TC_THIN, TC_THICK, MUX_RON_TC,
                    POT_I_MAX, N_TAPS)

# Weight topology (same order as the repo's make_xor_network)
SRC = ["X1", "X1", "X1C", "X1C", "X2", "X2", "X2C", "X2C", "VLOW", "VLOW", "VHIGH", "VHIGH",
       "H1", "H1", "H2", "H2"]
DST = ["H1", "H2", "H1", "H2", "H1", "H2", "H1", "H2", "H1", "H2", "H1", "H2",
       "YP", "YN", "YP", "YN"]
FREE = ["X1", "X1C", "X2", "X2C", "H1", "H2", "YP", "YN"]
IDX = {n: i for i, n in enumerate(FREE)}
FIXED = ("VLOW", "VHIGH")


def _diode_fwd(v, Is, nvt, rs):
    """Current through a diode (anode-cathode voltage v) with series resistance."""
    if rs <= 0:
        e = np.exp(np.clip(v / nvt, -60, 60))
        i = Is * (e - 1.0)
        return i, Is * e / nvt
    x = np.log(Is * rs / nvt) + (v + Is * rs) / nvt
    w = np.real(wrightomega(x))
    i = nvt / rs * w - Is
    g = (i + Is) / (nvt + rs * (i + Is))
    return i, g


class BoardPhysics:
    """A board at a fixed temperature and supply. Solve many states quickly."""

    def __init__(self, board, temp_c=25.0, vcc=None, aol=OPAMP_AOL):
        self.b = board
        self.T = temp_c
        self.vcc = board.vcc if vcc is None else vcc
        dt = temp_c - 25.0
        b = board

        def thin(r):
            return r * (1 + TC_THIN * dt)

        def vos(k):
            return b.vos[k] + b.drift[k] * dt

        rd = {k: thin(v) for k, v in b.r_div.items()}
        vcc = self.vcc
        self.v_low_raw = vcc * rd["R4"] / (rd["R3"] + rd["R4"])
        self.v_high_raw = vcc * rd["R6"] / (rd["R5"] + rd["R6"])
        self.v_mid_raw = vcc * rd["R2"] / (rd["R1"] + rd["R2"])
        self.v = {
            "VLOW": self.v_low_raw + vos("vlow"),
            "VHIGH": self.v_high_raw + vos("vhigh"),
            "VMID_H1": self.v_mid_raw + vos("vmid_h1"),
            "VMID_H2": self.v_mid_raw + vos("vmid_h2"),
            "VMID_PUMP": self.v_mid_raw + vos("vmid_pump"),
        }
        self.ron = {k: r * (1 + MUX_RON_TC * dt) for k, r in b.mux_ron.items()}
        self.r_series = b.r_series * (1 + TC_THICK * dt)
        tk = temp_c + 273.15
        self.vt = K_B_Q * tk
        self.diodes = [(d.is_at(temp_c), d.N * self.vt, d.Rs) for d in b.diodes]
        scale = 2.0 ** (dt / 10.0)
        self.leak = {k: v * scale for k, v in b.leak25.items()}
        self.aol = aol
        self.pump_vos = {"A": vos("pumpA"), "B": vos("pumpB")}
        self.pred_vos = vos("pred")
        self.comp_vos = vos("comp")
        self._pot_cache = {}

    # ------------------------------------------------------------ weights
    def weight_resistances(self, taps):
        out = np.empty(16)
        for k, t in enumerate(taps):
            key = (k, int(t))
            r = self._pot_cache.get(key)
            if r is None:
                r = self.b.pots[k].resistance(int(t), self.T)
                self._pot_cache[key] = r
            out[k] = self.r_series[k] + r
        return out

    # ------------------------------------------------------------ DAC + pumps
    def dac_voltage(self, ch, code):
        d = self.b.dac
        code = int(np.clip(code, 0, 4095))
        off = d["offA"] if ch == "A" else d["offB"]
        inl = d["inlA"] if ch == "A" else d["inlB"]
        v = code / 4096.0 * 2.0 * d["vref"] + off + inl * np.sin(np.pi * code / 4096.0)
        return float(np.clip(v, 0.0, self.vcc - 0.01))

    def pump_norton(self, ch, vdac):
        """Current into the load node as c0 + c1*V_load, plus op-amp output as o0 + oY*V_load."""
        p = self.b.pump[ch]
        dt = self.T - 25.0
        gin, gset = 1 / (p["Rin"] * (1 + TC_THIN * dt)), 1 / (p["Rset"] * (1 + TC_THIN * dt))
        gref, gfb = 1 / (p["Rref"] * (1 + TC_THIN * dt)), 1 / (p["Rfb"] * (1 + TC_THIN * dt))
        gout = 1 / (p["Rout"] * (1 + TC_THIN * dt))
        vm = self.v["VMID_PUMP"]
        p0, py = vdac * gin / (gin + gset), gset / (gin + gset)
        a, bb = gref / (gref + gfb), gfb / (gref + gfb)
        k = self.aol / (1 + self.aol * bb)
        o0, oy = k * (p0 + self.pump_vos[ch] - a * vm), k * py
        c0 = p0 * gset + o0 * gout
        c1 = (py - 1) * gset + (oy - 1) * gout
        return c0, c1, o0, oy

    # ------------------------------------------------------------ solve
    def solve(self, taps=None, x=(0, 0), vdac=None, inj=None, R=None, x0=None):
        """Equilibrium for weights (taps or explicit R), input bits x, DAC voltages.

        vdac: (V_A, V_B) actual DAC output voltages; None = pumps unpowered (repo-style).
        inj:  extra ideal current (into YP, into YN), for cross-checks with the repo solver.
        Returns dict of node voltages plus diagnostics.
        """
        if R is None:
            R = self.weight_resistances(taps)
        g = 1.0 / R
        n = 8
        G = np.zeros((n, n))
        rhs = np.zeros(n)
        fixed = {"VLOW": self.v["VLOW"], "VHIGH": self.v["VHIGH"]}
        for k in range(16):
            s, d = SRC[k], DST[k]
            j = IDX[d]
            G[j, j] += g[k]
            if s in fixed:
                rhs[j] += g[k] * fixed[s]
            else:
                i = IDX[s]
                G[i, i] += g[k]
                G[i, j] -= g[k]
                G[j, i] -= g[k]
        # mux switches: X1 = V_HIGH when bit set, X1C the complement
        x1, x2 = x
        srcs = {"X1": "VHIGH" if x1 else "VLOW", "X1C": "VLOW" if x1 else "VHIGH",
                "X2": "VHIGH" if x2 else "VLOW", "X2C": "VLOW" if x2 else "VHIGH"}
        for node, src in srcs.items():
            gr = 1.0 / self.ron[node.lower()]
            G[IDX[node], IDX[node]] += gr
            rhs[IDX[node]] += gr * fixed[src]
        # pumps
        pump_out = {}
        if vdac is not None:
            for ch, node, vd in (("A", "YP", vdac[0]), ("B", "YN", vdac[1])):
                c0, c1, o0, oy = self.pump_norton(ch, vd)
                G[IDX[node], IDX[node]] -= c1
                rhs[IDX[node]] += c0
                pump_out[ch] = (o0, oy)
        if inj is not None:
            rhs[IDX["YP"]] += inj[0]
            rhs[IDX["YN"]] += inj[1]
        for node in ("H1", "H2", "YP", "YN"):
            rhs[IDX[node]] += self.leak[node]

        E = np.zeros((n, 2))
        E[IDX["H1"], 0] = 1.0
        E[IDX["H2"], 1] = 1.0
        sol = np.linalg.solve(G, np.column_stack([rhs, E]))
        v0, Z = sol[:, 0], sol[:, 1:]
        hi = [IDX["H1"], IDX["H2"]]
        Zh = Z[hi, :]
        vref = np.array([self.v["VMID_H1"], self.v["VMID_H2"]])
        h0 = v0[hi]

        def id_into(h):
            cur = np.zeros(2)
            dcur = np.zeros(2)
            for m in range(2):
                v = h[m] - vref[m]
                Is_a, nvt_a, rs_a = self.diodes[2 * m]       # node -> vmid
                Is_b, nvt_b, rs_b = self.diodes[2 * m + 1]   # vmid -> node
                ia, ga = _diode_fwd(v, Is_a, nvt_a, rs_a)
                ib, gb = _diode_fwd(-v, Is_b, nvt_b, rs_b)
                cur[m] = -(ia - ib)
                dcur[m] = -(ga + gb)
            return cur, dcur

        h = np.array(x0, dtype=float) if x0 is not None else np.clip(h0, vref - 0.25, vref + 0.25)
        for _ in range(200):
            idv, did = id_into(h)
            F = h - h0 - Zh @ idv
            J = np.eye(2) - Zh * did[None, :]
            dx = -np.linalg.solve(J, F)
            step = np.max(np.abs(dx))
            if step > 0.05:
                dx *= 0.05 / step
            h = h + dx
            if step < 1e-11:
                break
        else:
            raise RuntimeError("diode Newton did not converge")
        idv, _ = id_into(h)
        V = v0 + Z @ idv
        out = {name: V[i] for name, i in IDX.items()}
        out.update(self.v)
        out["I_diode_H1"], out["I_diode_H2"] = -idv[0], -idv[1]
        # wiper currents and pump compliance
        allv = dict(out)
        cur = np.array([(allv[SRC[k]] - allv[DST[k]]) * g[k] for k in range(16)])
        out["I_weight_max"] = float(np.max(np.abs(cur)))
        out["wiper_over_limit"] = bool(np.any(np.abs(cur) > POT_I_MAX))
        comp_ok = True
        for ch, node in (("A", "YP"), ("B", "YN")):
            if ch in pump_out:
                o0, oy = pump_out[ch]
                vo = o0 + oy * out[node]
                out[f"pump{ch}_out"] = vo
                if not (OPAMP_SWING <= vo <= self.vcc - OPAMP_SWING):
                    comp_ok = False
        out["pump_in_compliance"] = comp_ok
        out["_h"] = h
        return out

    # ------------------------------------------------------------ classifier
    def pred_voltage(self, st):
        """U1C output: V_MID_PUMP + YP_BUF - YN_BUF with real resistors and offsets."""
        r = self.b.pred_r
        ypb = st["YP"] + self.b.buf_vos["YP"]
        ynb = st["YN"] + self.b.buf_vos["YN"]
        vplus = (ypb / r["R_D1"] + st["VMID_PUMP"] / r["R_D2"]) / (1 / r["R_D1"] + 1 / r["R_D2"])
        vplus += self.pred_vos
        return vplus * (1 + r["R_D4"] / r["R_D3"]) - ynb * r["R_D4"] / r["R_D3"]

    def thresholds(self):
        """Comparator switching points on PRED: (to class 1, back to class 0), in volts."""
        r = self.b.thr_r
        vth = self.vcc * r["R_TH2"] / (r["R_TH1"] + r["R_TH2"])
        rth = r["R_TH1"] * r["R_TH2"] / (r["R_TH1"] + r["R_TH2"]) + r["R_HYS1"]

        def node(vout):
            return (vth / rth + vout / r["R_HYS2"]) / (1 / rth + 1 / r["R_HYS2"])

        up = node(self.vcc - 0.02) + self.comp_vos     # output high (class 0 showing)
        dn = node(0.1) + self.comp_vos                 # output low, sinking LED current
        return up, dn

    def led_class(self, st, margin=0.0):
        """1 / 0 if the LEDs unambiguously show that class from either prior state, else None."""
        p = self.pred_voltage(st)
        up, dn = self.thresholds()
        if p > up + margin:
            return 1
        if p < dn - margin:
            return 0
        return None
