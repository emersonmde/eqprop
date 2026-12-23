"""How big the EqProp nudge is at the hidden and output nodes (writes results/nudge_signal.json)."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
import json
import numpy as np
sys.path.insert(0, HERE)
from board_model.parts import sample_board
from board_model.board import BoardPhysics
from board_model.firmware_model import true_zero_code, PATTERNS
rng = np.random.default_rng(3)
out = {}
for I in (0.1e-6, 0.5e-6, 1e-6):
    dH=[]; dY=[]
    for s in range(30):
        b = sample_board(900+s); T = rng.uniform(0,40)
        ph = BoardPhysics(b, T)
        za, zb = true_zero_code(ph,'A'), true_zero_code(ph,'B')
        dc = int(round(I/2e-6/1e-3))
        for t in range(4):
            taps = rng.integers(0,257,16); x = PATTERNS[t][0]
            sp = ph.solve(taps, x, vdac=(ph.dac_voltage('A',za+dc), ph.dac_voltage('B',zb-dc)))
            sn = ph.solve(taps, x, vdac=(ph.dac_voltage('A',za-dc), ph.dac_voltage('B',zb+dc)))
            dH += [abs(sp['H1']-sn['H1']), abs(sp['H2']-sn['H2'])]
            dY += [abs((sp['YP']-sp['YN'])-(sn['YP']-sn['YN']))]
    out[f'{I*1e6:.1f}uA'] = dict(dH_med_uV=float(np.median(dH)*1e6), dH_p10_uV=float(np.percentile(dH,10)*1e6), dY_med_mV=float(np.median(dY)*1e3))
    print(I, out[f'{I*1e6:.1f}uA'])
json.dump(out, open(os.path.join(HERE, 'results', 'nudge_signal.json'), 'w'), indent=1)
