"""Cross-check: the board model with parts idealized equals the repo solver (sim/eqprop)."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
import numpy as np
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..'))   # sim/: the repo's eqprop package
from board_model.parts import nominal_board
from board_model.board import BoardPhysics
from eqprop.xor import make_xor_network, XOR_DATASET
from eqprop.network import solve_network
net = make_xor_network()
b = nominal_board()
for k in b.mux_ron: b.mux_ron[k] = 1e-9
ph = BoardPhysics(b, 25.0, 5.0)
ph.vt = 0.02585
ph.diodes = [(1e-7, 1.1*0.02585, 0.0)]*4
rng = np.random.default_rng(1)
worst = 0
for trial in range(50):
    R = 1/rng.uniform(1/102.5e3, 1/2.56e3, 16)
    for (inp, t), x in zip(XOR_DATASET, [(0,0),(0,1),(1,0),(1,1)]):
        for inj in [(0,0),(3e-7,-3e-7)]:
            vr = solve_network(net, inp, R, nudge=np.array([0,0,inj[0],inj[1]]))
            st = ph.solve(R=R, x=x, inj=inj)
            mine = np.array([st['H1'],st['H2'],st['YP'],st['YN']])
            worst = max(worst, np.max(np.abs(mine-vr)))
print('max |mine - repo| over 400 solves: %.3e V' % worst)
