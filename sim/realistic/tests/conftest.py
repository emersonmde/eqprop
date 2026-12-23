"""Lets these tests import the board model (sim/realistic) and the repo solver (sim/eqprop)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
for p in (os.path.join(HERE, ".."), os.path.join(HERE, "..", "..")):
    p = os.path.normpath(p)
    if p not in sys.path:
        sys.path.insert(0, p)
