"""Tests for plot_training.py against sample_log.txt (made by sim_log.cpp
from the simulated board). Run from firmware/:  python3 -m unittest tools/test_plot_training.py"""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import plot_training as pt  # noqa: E402

SAMPLE = os.path.join(HERE, "sample_log.txt")


class ParseTest(unittest.TestCase):
    def setUp(self):
        with open(SAMPLE) as fh:
            self.runs = pt.parse_lines(fh)

    def test_two_runs_that_pass(self):
        self.assertEqual(2, len(self.runs))
        for r in self.runs:
            self.assertEqual("PASS", r.result)
            self.assertEqual("XOR", r.function)
            self.assertEqual((163, 132, 20), (r.high_mv, r.low_mv, r.margin_mv))
            self.assertEqual(["00", "01", "10", "11"], [c.label for c in r.cases])
            self.assertEqual([False, True, True, False], [c.expect_high for c in r.cases])

    def test_epochs_numbered_and_complete(self):
        for r in self.runs:
            self.assertEqual(list(range(1, len(r.epochs) + 1)), [e.epoch for e in r.epochs])
            for e in r.epochs:
                self.assertEqual(4, len(e.out_mv))
                self.assertEqual(4, len(e.ok))
            # Passing needs two right epochs in a row: the last two are all right.
            self.assertTrue(r.epochs[-1].all_ok and r.epochs[-2].all_ok)
            self.assertLess(r.epochs[-1].loss, r.epochs[0].loss)

    def test_flags_match_thresholds(self):
        for r in self.runs:
            for e in r.epochs:
                for c, v, ok in zip(r.cases, e.out_mv, e.ok):
                    # Outputs are printed to 0.1 mV; stay clear of the edge.
                    edge = r.high_mv + r.margin_mv if c.expect_high else r.low_mv - r.margin_mv
                    if abs(v - edge) > 0.2:
                        self.assertEqual(v > edge if c.expect_high else v < edge, ok)

    def test_garbled_and_partial_lines_skipped(self):
        lines = ["CASES,163,132,20,00:0,01:300,10:300,11:0",
                 "EPOCH,1,0.09,2,6,1000,1.0,1,2.0,0,3.0,0,4.0,1",
                 "EPOCH,2,0.0x8,2,6,1000,1.0,1",          # garbled
                 "EPOCH,3,0.08,2,6,1000,1.0,1,2.0,0,3.0",  # cut off
                 "TRAIN,done,3,FAIL,epoch-limit"]
        runs = pt.parse_lines(lines)
        self.assertEqual(1, len(runs[0].epochs))
        self.assertEqual("FAIL,epoch-limit", runs[0].result)

    def test_restart_lines(self):
        lines = ["CASES,163,132,20,00:0,01:300,10:300,11:0",
                 "EPOCH,1,0.09,2,6,1000,1.0,1,2.0,0,3.0,0,4.0,1",
                 "TRAIN,restart,151,1",
                 "EPOCH,2,0.08,2,6,1000,1.0,1,2.0,0,3.0,0,4.0,1",
                 "TRAIN,restart,302,2",
                 "TRAIN,done,400,PASS"]
        runs = pt.parse_lines(lines)
        self.assertEqual([151, 302], runs[0].restarts)
        self.assertEqual("PASS", runs[0].result)
        self.assertIn("fresh weights at epoch 151, 302", pt.summary(runs[0], 1))
        self.assertEqual([], self.runs[0].restarts)

    def test_function_is_named_from_the_cases(self):
        for targets, name in (("0,300,300,0", "XOR"), ("0,0,0,300", "AND"),
                              ("0,300,300,300", "OR"), ("300,300,300,0", "NAND"),
                              ("300,0,0,300", None)):
            cases = ",".join(f"{b}:{t}" for b, t in zip(("00", "01", "10", "11"), targets.split(",")))
            epoch = "EPOCH,1,0.09,2,6,1000,1.0,1,2.0,0,3.0,0,4.0,1"
            # A log from before the FUNCTION line reads the same as a new one.
            old = pt.parse_lines(["MODE,training", "CASES,163,132,20," + cases, epoch])
            new = pt.parse_lines(["WEIGHTS,restored,0", "FUNCTION,XOR", "MODE,training", f"FUNCTION,{name}",
                                  "CASES,163,132,20," + cases, epoch])
            for runs in (old, new):
                self.assertEqual(1, len(runs))
                self.assertEqual(name, runs[0].function)
                self.assertEqual(1, len(runs[0].epochs))
                self.assertIn(f"run 1: {name + ', ' if name else ''}1 epochs", pt.summary(runs[0], 1))

    def test_summary_text(self):
        s = pt.summary(self.runs[-1], 2)
        self.assertIn("result PASS", s)
        self.assertIn("X1=1 X2=0", s)


@unittest.skipUnless(__import__("importlib").util.find_spec("matplotlib"), "needs matplotlib")
class PlotTest(unittest.TestCase):
    def test_saves_png(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "run.png")
            pt.main([SAMPLE, "--run", "1", "--out", out])
            self.assertGreater(os.path.getsize(out), 10000)

    def test_saves_png_with_restart(self):
        with tempfile.TemporaryDirectory() as d:
            log = os.path.join(d, "log.txt")
            with open(SAMPLE) as fh:
                lines = fh.read().splitlines()
            # Put a restart into the first run, before its tenth epoch.
            i = next(k for k, l in enumerate(lines) if l.startswith("EPOCH,10,"))
            lines.insert(i, "TRAIN,restart,10,1")
            with open(log, "w") as fh:
                fh.write("\n".join(lines) + "\n")
            out = os.path.join(d, "run.png")
            pt.main([log, "--run", "1", "--out", out])
            self.assertGreater(os.path.getsize(out), 10000)


if __name__ == "__main__":
    unittest.main()
