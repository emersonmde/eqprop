"""The repo's firmware core (firmware/lib/eqprop_core, unchanged) running on the board model.

Needs a C++ compiler; the library is built on first use (fwsim/build.py).
"""
import json
import os
import shutil

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.normpath(os.path.join(HERE, "..", "..", "..", "firmware", "lib", "eqprop_core", "src"))

pytestmark = [
    pytest.mark.skipif(not any(shutil.which(c) for c in ("c++", "clang++", "g++")) and not os.environ.get("CXX"),
                       reason="no C++ compiler"),
    pytest.mark.skipif(not os.path.isdir(FW) and not os.environ.get("EQPROP_FW_SRC"),
                       reason="firmware/ not in this checkout"),
]


def test_firmware_trains_a_sampled_board():
    from fwsim.run import run_board

    r = run_board(0)
    assert r["post_passed"] and r["post_warn_count"] == 0
    assert r["fw_result"] == "PASS" and r["true_ok"]


@pytest.mark.parametrize("switches, name", [((0, 0), "XOR"), ((1, 1), "AND"), ((1, 0), "OR"), ((0, 1), "NAND")])
def test_switches_pick_the_function(switches, name):
    """SW1/SW2 pick what SW3 trains; the board then really does it (LEDs judged by the board model)."""
    from fwsim.run import run_board

    r = run_board(1, sw=switches)
    assert r["function"] == name
    assert r["fw_result"] == "PASS" and r["true_ok"]


@pytest.mark.parametrize("switches, settle_ms", [((0, 0), 10), ((0, 1), 0)])
def test_input_settle_depends_on_the_switches(switches, settle_ms):
    """Board 1's 10 ms input settle: the Nano drives MUX_A/B against SW1/SW2 (10k each)."""
    from fwsim.board1 import TEMP, OUT, make_board
    from fwsim.board1_run import EXTRAS
    from fwsim.run import run_board

    p = json.load(open(OUT))["params"]
    r = run_board(0, temp=TEMP, board=make_board(p), extras=EXTRAS, sw=switches, max_epochs=1)
    assert r["cal"]["settle_inputs"] == settle_ms
    assert r["cal"]["settle_pumps"] == 0
