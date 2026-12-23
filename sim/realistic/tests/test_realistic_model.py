"""The realistic DC board model against the repo solver and ngspice, and against board 1."""
import json
import os
import shutil

import numpy as np
import pytest

from board_model.board import BoardPhysics
from board_model.parts import nominal_board, sample_board

HERE = os.path.dirname(os.path.abspath(__file__))


def test_matches_repo_solver_with_ideal_parts():
    from eqprop.network import solve_network
    from eqprop.xor import XOR_DATASET, make_xor_network

    net = make_xor_network()
    b = nominal_board()
    for k in b.mux_ron:
        b.mux_ron[k] = 1e-9
    ph = BoardPhysics(b, 25.0, 5.0)
    ph.vt = 0.02585
    ph.diodes = [(1e-7, 1.1 * 0.02585, 0.0)] * 4
    rng = np.random.default_rng(1)
    worst = 0.0
    for _ in range(5):
        R = 1 / rng.uniform(1 / 102.5e3, 1 / 2.56e3, 16)
        for (inp, _t), x in zip(XOR_DATASET, [(0, 0), (0, 1), (1, 0), (1, 1)]):
            for inj in [(0, 0), (3e-7, -3e-7)]:
                vr = solve_network(net, inp, R, nudge=np.array([0, 0, inj[0], inj[1]]))
                st = ph.solve(R=R, x=x, inj=inj)
                mine = np.array([st["H1"], st["H2"], st["YP"], st["YN"]])
                worst = max(worst, float(np.max(np.abs(mine - vr))))
    assert worst < 1e-9


@pytest.mark.skipif(shutil.which("ngspice") is None, reason="ngspice not installed")
def test_matches_ngspice_on_a_sampled_board():
    import sys
    sys.path.insert(0, os.path.join(HERE, "..", "spice_check"))
    import netlist as nl

    rng = np.random.default_rng(7)
    ph = BoardPhysics(sample_board(3), 40.0)
    worst = 0.0
    for _ in range(2):
        taps = rng.integers(0, 257, 16)
        x = tuple(int(v) for v in rng.integers(0, 2, 2))
        vdac = (ph.v["VMID_PUMP"] + 0.2, ph.v["VMID_PUMP"] - 0.3)
        st = ph.solve(taps, x, vdac=vdac)
        sp = nl.run(ph, taps, x, vdac)
        worst = max(worst, max(abs(st[k] - sp[k]) for k in sp))
    assert worst < 20e-6


def test_board1_fit_reproduces_the_self_test():
    from fwsim.board1 import MEASURED, make_board, post_numbers

    p = json.load(open(os.path.join(HERE, "..", "results", "board1_fit.json")))["params"]
    m = post_numbers(make_board(p))
    for n in ("H1", "H2", "YP", "YN"):
        assert abs(m["node_high_minus_low_mv"][n] - MEASURED["node_high_minus_low_mv"][n]) < 1.0
        assert abs(m["split_mv"][n] - MEASURED["split_mv"][n]) < 1.0
    for n in ("YP", "YN"):
        assert abs(m["pump_swing_mv"][n] - MEASURED["pump_swing_mv"][n]) < 0.3
    assert tuple(m["zero_codes"]) == tuple(MEASURED["zero_codes"])
