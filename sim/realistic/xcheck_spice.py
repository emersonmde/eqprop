"""Cross-check: the board model against ngspice on sampled boards (needs ngspice)."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
import numpy as np
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, 'spice_check'))
from board_model.parts import sample_board
from board_model.board import BoardPhysics
import netlist as nl
rng = np.random.default_rng(7)
worst = 0; n=0; rows=[]
for seed in range(6):
    b = sample_board(seed)
    for T in (0.0, 25.0, 40.0):
        ph = BoardPhysics(b, T)
        for trial in range(3):
            taps = rng.integers(0, 257, 16)
            x = tuple(rng.integers(0,2,2))
            vdac = (ph.v['VMID_PUMP'] + rng.uniform(-0.4,0.4), ph.v['VMID_PUMP'] + rng.uniform(-0.4,0.4))
            st = ph.solve(taps, x, vdac=vdac)
            sp = nl.run(ph, taps, x, vdac)
            d = max(abs(st[k]-sp[k]) for k in sp)
            worst = max(worst, d); n += 1
print(f'{n} states (6 boards x 0/25/40 C x 3 random taps/inputs/DAC): max |python - ngspice| = {worst*1e6:.3f} uV')
