"""Supply load-step response of the four ADC nodes, for the firmware-in-the-loop HAL.

One ngspice run (transient/supply_tails.step_response) on a typical sampled board at 25 C:
node deviation per (amp of extra +5 V load x ohm of USB path resistance) versus time.
The settling study found this linear in current, independent of the path resistance once normalized,
and nearly the same across boards, so one curve serves every simulated board.
Writes results/fwsim_supply_step.npz (tt in s, resp[4] in V/(A*ohm)).
Usage: python3 -m fwsim.supply_response
"""
import numpy as np

from board_model.parts import sample_board
from board_model.board import BoardPhysics
from board_model.firmware_model import true_zero_code
from transient.supply_tails import step_response, NODES


def main():
    b = sample_board(20000)
    ph = BoardPhysics(b, 25.0, b.vcc)
    taps = np.full(16, 128)
    za, zb = true_zero_code(ph, "A"), true_zero_code(ph, "B")
    tt, resp = step_response(ph, taps, (0, 0), (ph.dac_voltage("A", za), ph.dac_voltage("B", zb)))
    grid = np.concatenate([np.linspace(0, 2e-3, 81)[:-1], np.geomspace(2e-3, 0.99, 120)])
    out = np.array([np.interp(grid, tt, resp[n]) for n in NODES])
    np.savez("results/fwsim_supply_step.npz", tt=grid, resp=out)
    for n, r in zip(NODES, out):
        print(n, "at 1 ms %.3f, 5 ms %.3f, 20 ms %.3f, 900 ms %.3f V/(A*ohm)" % tuple(np.interp([1e-3, 5e-3, 20e-3, 0.9], grid, r)))


if __name__ == "__main__":
    main()
