"""ngspice transient netlist of the whole analog core of one sampled board (settling study).

Element values come from board_model/parts.py (the same sampled Board as the DC model) plus the
time-domain values in transient/parts_ac.py. Op-amps are a two-pole macro-model with slew
limit, output resistance, input capacitance and rail clamp (TI vendor models unreachable).

Events (all times in seconds):
  ('x', t, (x1, x2))          input bits change (TMUX1133 switch with charge injection)
  ('dac', t, (vA, vB))        DAC output voltages change (slew + settling)
  ('pot', t, k, new_tap)      weight k changes tap (break-before-make gap + charge kick)
  ('load', t, amps)           extra +5 V load current from this time on (LEDs, I2C, ...)
"""

import math
import os
import subprocess
import tempfile

import numpy as np

from board_model.board import SRC, DST
from board_model.parts import TC_THIN, TC_THICK, MUX_RON_TC
from transient import parts_ac as A

NODE = {"X1": "x1", "X1C": "x1c", "X2": "x2", "X2C": "x2c", "VLOW": "vlow", "VHIGH": "vhigh",
        "H1": "h1", "H2": "h2", "YP": "yp", "YN": "yn"}
SAVE = ["h1", "h2", "yp", "yn", "h1adc", "h2adc", "ypadc", "ynadc", "vlow", "vhigh", "vmid_h1",
        "vmid_pump", "pred", "vcc", "oA", "oB", "x1", "pA", "vmidraw"]

OPAMP_SUBCKT = """
.subckt oa inp inn out vdd vos=0
Cip inp 0 {cin}
Cim inn 0 {cin}
Vos inpo inp {{vos}}
B1 0 n1 I={imax}*tanh(({gm}/{imax})*(V(inpo)-V(inn)))
C1 n1 0 {cc}
R1 n1 0 {rdc}
E2 n2 0 n1 0 1
R2 n2 n3 1k
C2 n3 0 {c2}
Bu nu 0 V=0.5*(V(n3)+V(vdd)-0.02-sqrt((V(n3)-V(vdd)+0.02)^2+1e-8))
Bo no 0 V=0.5*(V(nu)+0.02+sqrt((V(nu)-0.02)^2+1e-8))
Ro no out {ro}
.ends oa
"""


def _opamp_lib():
    cc = 10e-12
    gm = 2 * math.pi * A.OPAMP_GBW * cc
    return OPAMP_SUBCKT.format(cin=A.OPAMP_CIN, imax=A.OPAMP_SLEW * cc, gm=gm, cc=cc,
                               rdc=10 ** (A.OPAMP_AOL_DB / 20) / gm,
                               c2=1 / (2 * math.pi * 1e3 * A.OPAMP_PM_POLE), ro=A.OPAMP_RO)


def _pwl(points):
    pts = []
    last_t = -1.0
    for t, v in points:
        if t <= last_t:
            t = last_t + 1e-12
        pts.append(f"{t:.12g} {v:.12g}")
        last_t = t
    pts.append(f"{max(last_t, 0) + 1e3:.12g} {points[-1][1]:.12g}")  # hold the last value
    return "PWL(" + " ".join(pts) + ")"


def netlist(ph, taps, x0, vdac0, events, tstop, tmax, r_supply=1.5, i_static=25e-3,
            vcc=None, da=True, opamp=True, nodeset=True, ic=False):
    b = ph.b
    dt = ph.T - 25.0
    vcc = ph.vcc if vcc is None else vcc
    L = ["* EqProp Rev B.1 transient", f".temp {ph.T}",
         ".options tnom=25 gmin=1e-12 reltol=1e-6 abstol=1e-14 vntol=1e-9 chgtol=1e-17 method=gear maxord=2",
         _opamp_lib()]

    # ---- supply: USB source, series path resistance, bulk caps, switching loads
    loads = [(0.0, i_static)]
    cur = i_static
    for ev in sorted((e for e in events if e[0] == "load"), key=lambda e: e[1]):
        loads += [(ev[1], cur), (ev[1] + 1e-7, i_static + ev[2])]
        cur = i_static + ev[2]
    rdv = b.r_div
    i_div = sum(vcc / (rdv[a] + rdv[c]) for a, c in (("R1", "R2"), ("R3", "R4"), ("R5", "R6")))
    L += [f"Vusb usb 0 {vcc + r_supply * (i_static + i_div)}", f"Rsup usb vcc {r_supply}",
          f"Cbulk vcc 0 {A.C_BULK}", f"Iload vcc 0 {_pwl(loads)}"]

    # ---- references: dividers, 1 uF X7R (+ dielectric absorption), buffers
    rd = {k: v * (1 + TC_THIN * dt) for k, v in b.r_div.items()}
    L += [f"R1 vcc vmidraw {rd['R1']}", f"R2 vmidraw 0 {rd['R2']}",
          f"R3 vcc vlowraw {rd['R3']}", f"R4 vlowraw 0 {rd['R4']}",
          f"R5 vcc vhighraw {rd['R5']}", f"R6 vhighraw 0 {rd['R6']}"]
    for n in ("vmidraw", "vlowraw", "vhighraw"):
        L.append(f"Cref_{n} {n} 0 {A.C_REF}")
        if da:
            for j, (frac, tau) in enumerate(A.DA_BRANCHES):
                c = frac * A.C_REF
                L += [f"Cda{j}_{n} {n} da{j}_{n} {c}", f"Rda{j}_{n} da{j}_{n} 0 {tau / c}"]
    vos = {k: b.vos[k] + b.drift[k] * dt for k in b.vos}

    def follower(name, inp, out, v):
        if opamp:
            return [f"X{name} {inp} {out} {out} vcc oa vos={v}"]
        return [f"E{name} {out} 0 {inp} 0 1"]

    L += follower("ulow", "vlowraw", "vlow", vos["vlow"])
    L += follower("uhigh", "vhighraw", "vhigh", vos["vhigh"])
    L += follower("umh1", "vmidraw", "vmid_h1", vos["vmid_h1"])
    L += follower("umh2", "vmidraw", "vmid_h2", vos["vmid_h2"])
    L += follower("ump", "vmidraw", "vmid_pump", vos["vmid_pump"])

    # ---- input muxes (TMUX1133): one switch to V_HIGH and one to V_LOW per X node
    xev = sorted((e for e in events if e[0] == "x"), key=lambda e: e[1])
    def bit_of(name, bits):
        x1, x2 = bits
        return {"x1": x1, "x1c": 1 - x1, "x2": x2, "x2c": 1 - x2}[name]
    for n in ("x1", "x1c", "x2", "x2c"):
        ron = b.mux_ron[n] * (1 + MUX_RON_TC * dt)
        st = bit_of(n, x0)
        # break-before-make: the closed switch opens over MUX_TRANS, the other closes after it
        ph_, pl_, qpts = [(0.0, st)], [(0.0, 1 - st)], [(0.0, 0.0)]
        for ev in xev:
            nb = bit_of(n, ev[2])
            if nb != st:
                t = ev[1]
                on, off = (ph_, pl_) if nb else (pl_, ph_)
                off += [(t, 1.0), (t + A.MUX_TRANS, 0.0)]
                on += [(t + A.MUX_TRANS, 0.0), (t + 2 * A.MUX_TRANS, 1.0)]
                i = A.MUX_QINJ / A.MUX_TRANS * (1 if nb else -1)
                qpts += [(t, 0.0), (t + 1e-12, i), (t + A.MUX_TRANS, i), (t + A.MUX_TRANS + 1e-12, 0.0)]
                st = nb
        L += [f".model swm_{n} sw(vt=0.5 vh=0 ron={ron} roff=1e12)",
              f"Vc_{n} c_{n} 0 {_pwl(ph_)}", f"Vci_{n} ci_{n} 0 {_pwl(pl_)}",
              f"S_{n}h vhigh {n} c_{n} 0 swm_{n}", f"S_{n}l vlow {n} ci_{n} 0 swm_{n}",
              f"Iq_{n} 0 {n} {_pwl(qpts)}", f"Cx_{n} {n} 0 {A.MUX_CON + A.C_TRACE}"]

    # ---- weights: series 2.49k at the source side, MCP4251 rheostat with W+B at the destination
    pev = {}
    for e in events:
        if e[0] == "pot":
            pev.setdefault(e[2], []).append((e[1], e[3]))
    dst_c = {n: 0.0 for n in ("h1", "h2", "yp", "yn")}
    for k in range(16):
        a, d = NODE[SRC[k]], NODE[DST[k]]
        rs = b.r_series[k] * (1 + TC_THICK * dt)
        L += [f"Rs{k+1} {a} m{k+1} {rs}", f"Cm{k+1} m{k+1} 0 {A.POT_CA + A.C_TRACE}"]
        dst_c[d] += A.POT_CW + A.POT_CB
        if k not in pev:
            L.append(f"Rp{k+1} m{k+1} {d} {b.pots[k].resistance(int(taps[k]), ph.T)}")
        else:
            # one switched resistor per tap value held; break-before-make gap between them
            seq = [(0.0, int(taps[k]))] + sorted(pev[k])
            qpts = [(0.0, 0.0)]
            for j, (t0, tap) in enumerate(seq):
                t_on = t0 + (A.POT_BREAK_US * 1e-6 if j else 0.0)
                t_off = seq[j + 1][0] if j + 1 < len(seq) else None
                pts = [(0.0, 0.0)] if j else [(0.0, 1.0)]
                if j:
                    pts += [(t_on, 0.0), (t_on + 10e-9, 1.0)]
                if t_off is not None:
                    pts += [(t_off, 1.0), (t_off + 10e-9, 0.0)]
                    i = A.POT_GLITCH_Q / 100e-9
                    qpts += [(t_off, 0.0), (t_off + 1e-12, i), (t_off + 100e-9, i), (t_off + 100e-9 + 1e-12, 0.0)]
                r = b.pots[k].resistance(tap, ph.T)
                L += [f"Vpc{k+1}_{j} pc{k+1}_{j} 0 {_pwl(pts)}",
                      f".model swp{k+1}_{j} sw(vt=0.5 vh=0 ron={r} roff=1e13)",
                      f"Sp{k+1}_{j} m{k+1} {d} pc{k+1}_{j} 0 swp{k+1}_{j}"]
            L.append(f"Iqp{k+1} 0 {d} {_pwl(qpts)}")

    # ---- node capacitance, diodes, leakage
    for n in ("h1", "h2", "yp", "yn"):
        L.append(f"Cn_{n} {n} 0 {dst_c[n] + A.C_TRACE}")
    for i, dd in enumerate(b.diodes):
        L.append(f".model DM{i} D(IS={dd.Is} N={dd.N} RS={max(dd.Rs, 1e-6)} EG={dd.EG} XTI={dd.XTI} "
                 f"CJO={A.DIODE_CJO} VJ={A.DIODE_VJ} M={A.DIODE_M} TT={A.DIODE_TT})")
    L += ["D1 h1 vmid_h1 DM0", "D2 vmid_h1 h1 DM1", "D3 h2 vmid_h2 DM2", "D4 vmid_h2 h2 DM3"]
    scale = 2.0 ** (dt / 10.0)
    for n in ("H1", "H2", "YP", "YN"):
        L.append(f"Ileak_{n} 0 {NODE[n]} {b.leak25[n] * scale}")

    # ---- DACs (MCP4822) and Howland pumps (TLV9062)
    dev = sorted((e for e in events if e[0] == "dac"), key=lambda e: e[1])
    for ci, (ch, node) in enumerate((("A", "yp"), ("B", "yn"))):
        v = vdac0[ci]
        pts = [(0.0, v)]
        for ev in dev:
            nv = ev[2][ci]
            if abs(nv - v) > 0:
                pts += [(ev[1], v), (ev[1] + abs(nv - v) / A.DAC_SLEW, nv)]
                v = nv
        p = {k: val * (1 + TC_THIN * dt) for k, val in b.pump[ch].items()}
        L += [f"Vdac{ch} dacr{ch} 0 {_pwl(pts)}", f"Rdf{ch} dacr{ch} dac{ch} 1k",
              f"Cdf{ch} dac{ch} 0 {A.DAC_TAU / 1e3}",
              f"Rin{ch} dac{ch} p{ch} {p['Rin']}", f"Rset{ch} p{ch} {node} {p['Rset']}",
              f"Rref{ch} vmid_pump n{ch} {p['Rref']}", f"Rfb{ch} o{ch} n{ch} {p['Rfb']}",
              f"Rout{ch} o{ch} {node} {p['Rout']}",
              f"Cp{ch} p{ch} 0 {A.C_TRACE}", f"Cnn{ch} n{ch} 0 {A.C_TRACE}"]
        L += [f"Xpump{ch} p{ch} n{ch} o{ch} vcc oa vos={vos['pump' + ch]}"] if opamp else \
             [f"Epump{ch} o{ch} 0 p{ch} n{ch} 1e6"]

    # ---- ADC buffers (U17) + 100 ohm / 1 nF C0G, PRED summer (U1C)
    for n in ("h1", "h2", "yp", "yn"):
        L += follower(f"b{n}", n, f"{n}buf", b.buf_vos[n.upper()])
        L += [f"Radc_{n} {n}buf {n}adc {A.R_ADC}", f"Cadc_{n} {n}adc 0 {A.C_ADC}"]
    pr = {k: val * (1 + TC_THIN * dt) for k, val in b.pred_r.items()}
    L += [f"Rd1 ypbuf pp {pr['R_D1']}", f"Rd2 vmid_pump pp {pr['R_D2']}",
          f"Rd3 ynbuf pm {pr['R_D3']}", f"Rd4 pred pm {pr['R_D4']}",
          f"Cpp pp 0 {A.C_TRACE}", f"Cpm pm 0 {A.C_TRACE}", f"Cpred pred 0 {A.C_COMP_IN + A.C_TRACE}"]
    L += ([f"Xpred pp pm pred vcc oa vos={vos['pred']}"] if opamp else ["Epred pred 0 pp pm 1e6"])

    # ---- start the DC operating point from the DC model's answer, so ngspice's .op converges
    # (without this, some boards fall back to a 'transient op' that is not the true equilibrium)
    if nodeset:
        st = ph.solve(taps, tuple(x0), tuple(vdac0))
        vr = {"vmidraw": vcc * rd["R2"] / (rd["R1"] + rd["R2"]),
              "vlowraw": vcc * rd["R4"] / (rd["R3"] + rd["R4"]),
              "vhighraw": vcc * rd["R6"] / (rd["R5"] + rd["R6"])}
        ns = dict(vr)
        ns.update({"vlow": st["VLOW"], "vhigh": st["VHIGH"], "vmid_h1": st["VMID_H1"],
                   "vmid_h2": st["VMID_H2"], "vmid_pump": st["VMID_PUMP"]})
        for n in ("x1", "x1c", "x2", "x2c", "h1", "h2", "yp", "yn"):
            ns[n] = st[n.upper()]
        for n in ("h1", "h2", "yp", "yn"):
            ns[f"{n}buf"] = ns[f"{n}adc"] = st[n.upper()] + b.buf_vos[n.upper()]
        for ch in ("A", "B"):
            if f"pump{ch}_out" in st:
                ns[f"o{ch}"] = min(max(st[f"pump{ch}_out"], 0.05), vcc - 0.05)
        ns["usb"] = ns["vcc"] = vcc
        if not ic:
            L.append(".nodeset " + " ".join(f"v({k})={v:.9g}" for k, v in ns.items()))
        else:
            # ngspice's DC solve can fail on some boards (it then falls back to a 'transient op'
            # that is not the equilibrium). Instead start the transient from the DC model's state:
            # every capacitor node at its equilibrium voltage, op-amp internals at their outputs.
            iv = dict(ns)
            g = {**{NODE[k]: st[k] for k in ("X1", "X1C", "X2", "X2C", "VLOW", "VHIGH")},
                 **{n: st[n.upper()] for n in ("h1", "h2", "yp", "yn")}}
            for k in range(16):
                a, dd = NODE[SRC[k]], NODE[DST[k]]
                rs = b.r_series[k] * (1 + TC_THICK * dt)
                rp = b.pots[k].resistance(int(taps[k]), ph.T)
                iv[f"m{k+1}"] = g[a] - (g[a] - g[dd]) * rs / (rs + rp)
            if da:
                for n in ("vmidraw", "vlowraw", "vhighraw"):
                    for j in range(len(A.DA_BRANCHES)):
                        iv[f"da{j}_{n}"] = 0.0  # no current through the DA branch at rest
            for ci, (ch, node) in enumerate((("A", "yp"), ("B", "yn"))):
                pr_ = {k: val * (1 + TC_THIN * dt) for k, val in b.pump[ch].items()}
                o = ns.get(f"o{ch}", ns[node])
                iv[f"dacr{ch}"] = iv[f"dac{ch}"] = vdac0[ci]
                iv[f"p{ch}"] = (vdac0[ci] * pr_["Rset"] + ns[node] * pr_["Rin"]) / (pr_["Rin"] + pr_["Rset"])
                iv[f"n{ch}"] = (ns["vmid_pump"] * pr_["Rfb"] + o * pr_["Rref"]) / (pr_["Rref"] + pr_["Rfb"])
            prd = {k: val * (1 + TC_THIN * dt) for k, val in b.pred_r.items()}
            ypb, ynb = iv["ypbuf"], iv["ynbuf"]
            iv["pp"] = (ypb * prd["R_D2"] + ns["vmid_pump"] * prd["R_D1"]) / (prd["R_D1"] + prd["R_D2"])
            iv["pm"] = iv["pp"]
            iv["pred"] = iv["pp"] * (1 + prd["R_D4"] / prd["R_D3"]) - ynb * prd["R_D4"] / prd["R_D3"]
            if opamp:
                inst = {"ulow": ("vlowraw", "vlow", "vlow"), "uhigh": ("vhighraw", "vhigh", "vhigh"),
                        "umh1": ("vmidraw", "vmid_h1", "vmid_h1"), "umh2": ("vmidraw", "vmid_h2", "vmid_h2"),
                        "ump": ("vmidraw", "vmid_pump", "vmid_pump"),
                        "pumpA": ("pA", "nA", "oA"), "pumpB": ("pB", "nB", "oB"), "pred": ("pp", "pm", "pred")}
                for n in ("h1", "h2", "yp", "yn"):
                    inst[f"b{n}"] = (n, f"{n}buf", f"{n}buf")
                for nm, (ip, im, out) in inst.items():
                    vo = iv.get(out, ns.get(out))
                    iv[f"x{nm}.n1"] = iv[f"x{nm}.n3"] = vo
            L.append(".ic " + " ".join(f"v({k})={v:.9g}" for k, v in iv.items()))

    L += [".control", "set wr_singlescale", "set wr_vecnames", "option numdgt=12",
          f"tran {tmax / 4:.6g} {tstop:.6g} 0 {tmax:.6g}" + (" uic" if ic else ""),
          "wrdata OUTFILE " + " ".join(f"v({n})" for n in SAVE), ".endc", ".end"]
    return "\n".join(L)


def run(ph, taps, x0, vdac0, events, tstop, tmax, **kw):
    """Run one transient. If ngspice's DC solve fails, rerun from the DC model's state (uic)."""
    res = _run1(ph, taps, x0, vdac0, events, tstop, tmax, **kw)
    if res["op_fallback"] and not kw.get("ic"):
        res = _run1(ph, taps, x0, vdac0, events, tstop, tmax, **{**kw, "ic": True})
        res["started_from_ic"] = True
    return res


def _run1(ph, taps, x0, vdac0, events, tstop, tmax, **kw):
    text = netlist(ph, taps, x0, vdac0, events, tstop, tmax, **kw)
    with tempfile.TemporaryDirectory() as d:
        f = os.path.join(d, "t.cir")
        out = os.path.join(d, "out.txt")
        open(f, "w").write(text.replace("OUTFILE", out))
        r = subprocess.run(["ngspice", "-b", f], capture_output=True, text=True, timeout=3600)
        if not os.path.exists(out):
            raise RuntimeError(r.stdout[-3000:] + r.stderr[-3000:])
        op_fallback = "Transient op started" in (r.stdout + r.stderr)
        data = np.loadtxt(out, skiprows=1)
    res = {"t": data[:, 0], "op_fallback": op_fallback}
    for i, n in enumerate(SAVE):
        res[n] = data[:, i + 1]
    return res
