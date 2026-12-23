"""Independent ngspice netlist for one sampled board, used to cross-check board.py.

Same element values as board_model/board.py, but written as a plain transistor-free netlist and
solved by ngspice's own .op Newton, with ngspice applying the diode temperature law (.temp).
Op-amps are VCVS (Aol from the datasheet typ) with their offset as a series source.
TI vendor macro-models are not used (they were not available when this was built), so this
checks the solver and the circuit topology, not the op-amp internals; at DC with uA-level loads
the vendor model would add little beyond Vos, which is modeled from the datasheet distribution.
"""

import os
import subprocess
import tempfile

from board_model.board import SRC, DST
from board_model.parts import OPAMP_AOL, TC_THIN, TC_THICK, MUX_RON_TC

NODE = {"X1": "x1", "X1C": "x1c", "X2": "x2", "X2C": "x2c", "VLOW": "vlow", "VHIGH": "vhigh",
        "H1": "h1", "H2": "h2", "YP": "yp", "YN": "yn"}


def netlist(ph, taps, x, vdac=None):
    b = ph.b
    dt = ph.T - 25.0
    L = ["* EqProp Rev B.1 realistic DC cross-check", f".temp {ph.T}", f".options tnom=25 gmin=1e-15 reltol=1e-9 abstol=1e-15 vntol=1e-9",
         f"VCC vcc 0 {ph.vcc}"]
    rd = {k: v * (1 + TC_THIN * dt) for k, v in b.r_div.items()}
    L += [f"R1 vcc vmidraw {rd['R1']}", f"R2 vmidraw 0 {rd['R2']}",
          f"R3 vcc vlowraw {rd['R3']}", f"R4 vlowraw 0 {rd['R4']}",
          f"R5 vcc vhighraw {rd['R5']}", f"R6 vhighraw 0 {rd['R6']}"]

    def buf(name, inp, out, vos):
        # follower: out = A*(inp + vos - out)
        return [f"Vos_{name} {inp} {name}_p {vos}", f"E_{name} {out} 0 {name}_p {out} {OPAMP_AOL}"]

    vos = {k: b.vos[k] + b.drift[k] * dt for k in b.vos}
    L += buf("ulow", "vlowraw", "vlow", -vos["vlow"])   # V(inp)-V(p)=vos_src -> p = inp - vos_src
    L += buf("uhigh", "vhighraw", "vhigh", -vos["vhigh"])
    L += buf("umh1", "vmidraw", "vmid_h1", -vos["vmid_h1"])
    L += buf("umh2", "vmidraw", "vmid_h2", -vos["vmid_h2"])
    L += buf("ump", "vmidraw", "vmid_pump", -vos["vmid_pump"])

    x1, x2 = x
    srcs = {"x1": "vhigh" if x1 else "vlow", "x1c": "vlow" if x1 else "vhigh",
            "x2": "vhigh" if x2 else "vlow", "x2c": "vlow" if x2 else "vhigh"}
    for n, s in srcs.items():
        L.append(f"Rmux_{n} {s} {n} {b.mux_ron[n] * (1 + MUX_RON_TC * dt)}")

    for k in range(16):
        rs = b.r_series[k] * (1 + TC_THICK * dt)
        rp = b.pots[k].resistance(int(taps[k]), ph.T)
        a, d = NODE[SRC[k]], NODE[DST[k]]
        L += [f"Rs{k+1} {a} w{k+1}m {rs}", f"Rp{k+1} w{k+1}m {d} {rp}"]

    for i, d in enumerate(b.diodes):
        rs = max(d.Rs, 1e-6)
        L.append(f".model DM{i} D(IS={d.Is} N={d.N} RS={rs} EG={d.EG} XTI={d.XTI})")
    L += ["D1 h1 vmid_h1 DM0", "D2 vmid_h1 h1 DM1", "D3 h2 vmid_h2 DM2", "D4 vmid_h2 h2 DM3"]

    scale = 2.0 ** (dt / 10.0)
    for n in ("H1", "H2", "YP", "YN"):
        # current INTO node from ground
        L.append(f"Ileak_{n} 0 {NODE[n]} {b.leak25[n] * scale}")

    if vdac is not None:
        for ch, node, vd in (("A", "yp", vdac[0]), ("B", "yn", vdac[1])):
            p = {k: v * (1 + TC_THIN * dt) for k, v in b.pump[ch].items()}
            L += [f"Vdac{ch} dac{ch} 0 {vd}",
                  f"Rin{ch} dac{ch} p{ch} {p['Rin']}", f"Rset{ch} p{ch} {node} {p['Rset']}",
                  f"Rref{ch} vmid_pump n{ch} {p['Rref']}", f"Rfb{ch} o{ch} n{ch} {p['Rfb']}",
                  f"Rout{ch} o{ch} {node} {p['Rout']}",
                  f"Vosp{ch} p{ch} pp{ch} {-vos['pump' + ch]}",
                  f"Ep{ch} o{ch} 0 pp{ch} n{ch} {OPAMP_AOL}"]
    L += [".control", "op", "print v(h1) v(h2) v(yp) v(yn)", ".endc", ".end"]
    return "\n".join(L)


def run(ph, taps, x, vdac=None):
    text = netlist(ph, taps, x, vdac)
    with tempfile.TemporaryDirectory() as d:
        f = os.path.join(d, "b.cir")
        open(f, "w").write(text)
        out = subprocess.run(["ngspice", "-b", f], capture_output=True, text=True, timeout=60).stdout
    vals = {}
    for line in out.splitlines():
        line = line.strip()
        for n in ("h1", "h2", "yp", "yn"):
            if line.startswith(f"v({n})"):
                vals[n.upper()] = float(line.split("=")[1])
    return vals
