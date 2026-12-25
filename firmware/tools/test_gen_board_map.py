"""Tests for gen_board_map.py. Run from firmware/:

    python3 -m unittest tools/test_gen_board_map.py

The first test is the drift check: it fails if board_map.h or
board_map.cpp no longer match tools/board_xor_revb1.py. When the firmware
sits in the eqprop repo (or EQPROP_REPO points at a checkout), the
description is also checked against sim/eqprop/xor.py and network.py,
read as text so numpy and scipy aren't needed.
"""
import ast
import copy
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import gen_board_map as gen  # noqa: E402

BOARD = gen.load(gen.DEFAULT_DESC)


def repo_sim():
    for root in (os.environ.get("EQPROP_REPO"), os.path.dirname(FW)):
        if root and os.path.exists(os.path.join(root, "sim", "eqprop", "xor.py")):
            return os.path.join(root, "sim", "eqprop")
    return None


class DriftTest(unittest.TestCase):
    def test_committed_files_match_the_description(self):
        # Fails if someone edits board_map.h/.cpp by hand, or changes the
        # description without rerunning tools/gen_board_map.py.
        self.assertEqual(0, gen.main(["--check"]))

    def test_check_catches_a_hand_edit(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(0, gen.main(["--out", d]))
            path = os.path.join(d, "board_map.cpp")
            with open(path) as fh:
                text = fh.read()
            with open(path, "w") as fh:
                fh.write(text.replace("{kPotU6, 0, 0, 6}", "{kPotU6, 0, 1, 6}"))
            err = sys.stderr
            sys.stderr = open(os.devnull, "w")
            try:
                self.assertEqual(1, gen.main(["--check", "--out", d]))
            finally:
                sys.stderr.close()
                sys.stderr = err


class DescriptionCheckTest(unittest.TestCase):
    def broken(self, change):
        b = copy.deepcopy(BOARD)
        change(b)
        with self.assertRaises(gen.DescriptionError) as cm:
            gen.check(b)
        return str(cm.exception)

    def test_the_board_passes(self):
        gen.check(BOARD)

    def test_unknown_terminal(self):
        self.assertIn("unknown terminal", self.broken(lambda b: setattr(b.weights[0], "b", "H3")))

    def test_wiper_used_twice(self):
        self.assertIn("already used", self.broken(lambda b: setattr(b.weights[1], "wiper", 0)))

    def test_weight_between_two_sources(self):
        self.assertIn("two sources", self.broken(lambda b: setattr(b.weights[0], "b", "X2")))

    def test_sample_needs_one_bit_per_input(self):
        self.assertIn("one 0/1 per input", self.broken(lambda b: setattr(b.functions[0].samples[0], "bits", "0")))

    def test_functions_cover_every_switch_position_once(self):
        self.assertIn("each of the 4", self.broken(lambda b: b.functions.pop()))
        self.assertIn("functions on switches", self.broken(lambda b: setattr(b.functions[1], "switches", "00")))
        self.assertIn("one 0/1 per input switch", self.broken(lambda b: setattr(b.functions[1], "switches", "1")))
        self.assertIn("sample counts", self.broken(lambda b: b.functions[1].samples.pop()))

    def test_limits_come_from_network_h(self):
        lim = gen.limits()
        def grow(b):
            b.weights.append(gen.Weight("W17", "X1", "YP", "U6", 0))
        self.assertEqual(16, lim["kMaxNetWeights"])
        self.assertIn("weights", self.broken(grow))

    def test_adc_input_range(self):
        self.assertIn("0..3", self.broken(lambda b: setattr(b.nodes[3], "ain", 4)))


class BoardFactsTest(unittest.TestCase):
    def test_chip_selects_match_pins_h(self):
        with open(os.path.join(FW, "src", "pins.h")) as fh:
            text = fh.read()
        table = text[text.index("kChipSelect"):text.index("};")]
        got = re.findall(r"^\s*(\w+),\s*// (CS_\w+)\s+(U\d+)", table, re.M)
        want = [(p.pin.lstrip("D"), p.cs, p.ref) for p in BOARD.pots + [BOARD.dac]]
        self.assertEqual(want, got)

    def test_sample_bits_put_the_first_input_in_bit_0(self):
        self.assertEqual(["0b00", "0b10", "0b01", "0b11"],
                         [gen.sample_bits(BOARD, s) for s in BOARD.functions[0].samples])


    def test_functions_are_what_their_names_say(self):
        ops = {"XOR": lambda a, b: a ^ b, "AND": lambda a, b: a & b,
               "OR": lambda a, b: a | b, "NAND": lambda a, b: 1 - (a & b)}
        self.assertEqual({"00": "XOR", "11": "AND", "10": "OR", "01": "NAND"},
                         {f.switches: f.name for f in BOARD.functions})
        for f in BOARD.functions:
            self.assertEqual({(a, b): 300 * ops[f.name](a, b) for a in (0, 1) for b in (0, 1)},
                             {(int(s.bits[0]), int(s.bits[1])): s.target_mv for s in f.samples})

    def test_function_tables_are_in_switch_order(self):
        # The firmware uses the switch bits (first switch = bit 0) as the index.
        _, source = gen.render(BOARD)
        self.assertIn('kFunctionName[kNumFunctions][5] EQ_PROGMEM = {"XOR", "OR", "NAND", "AND"};', source)


@unittest.skipUnless(repo_sim(), "eqprop repo not found (set EQPROP_REPO)")
class RepoMatchTest(unittest.TestCase):
    """The description's network is the repo's make_xor_network()."""

    @classmethod
    def setUpClass(cls):
        sim = repo_sim()
        with open(os.path.join(sim, "xor.py")) as fh:
            cls.xor = fh.read()
        with open(os.path.join(sim, "network.py")) as fh:
            cls.network = fh.read()
        tree = ast.parse(cls.xor)
        fn = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "make_xor_network")
        cls.conns = next(ast.literal_eval(n.value) for n in ast.walk(fn)
                         if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "connections")
        call = next(n for n in ast.walk(fn) if isinstance(n, ast.Call) and getattr(n.func, "id", "") == "Network")
        cls.kw = {k.arg: k.value for k in call.keywords}

    def test_connections(self):
        terms = [s.name for s in BOARD.sources] + [n.name for n in BOARD.nodes]
        mine = [(terms.index(w.a), terms.index(w.b)) for w in BOARD.weights]
        self.assertEqual(self.conns, mine)

    def test_sizes_outputs_and_nudge(self):
        lit = lambda k: ast.literal_eval(self.kw[k])
        self.assertEqual(len(BOARD.sources), lit("n_fixed"))
        self.assertEqual(len(BOARD.nodes), lit("n_free"))
        names = [n.name for n in BOARD.nodes]
        signs = {names.index(p.node): float(p.sign) for p in BOARD.pumps}
        self.assertEqual(lit("nudge_signs"), signs)
        pos = next(p.node for p in BOARD.pumps if p.sign > 0)
        neg = next(p.node for p in BOARD.pumps if p.sign < 0)
        self.assertEqual((lit("output_pos_idx"), lit("output_neg_idx")), (names.index(pos), names.index(neg)))

    def test_rails(self):
        hi = float(re.search(r"_R_DIV_HI = ([\d.e]+)", self.xor).group(1)) / 1e3
        lo = float(re.search(r"_R_DIV_LO = ([\d.e]+)", self.xor).group(1)) / 1e3
        self.assertEqual((hi, lo), BOARD.divider_kohm)

    def test_dataset(self):
        # The function for both switches at 0; the others aren't in the repo's model.
        xor = BOARD.functions[0]
        self.assertEqual(("XOR", "00"), (xor.name, xor.switches))
        body = self.xor[self.xor.index("XOR_DATASET = ["):]
        rows = re.findall(r"make_inputs\((V_\w+), (V_\w+)\), ([\d.]+)\)", body)[:len(xor.samples)]
        want = [("01"[a == "V_HIGH"] + "01"[b == "V_HIGH"], round(float(t) * 1000)) for a, b, t in rows]
        self.assertEqual(want, [(s.bits, s.target_mv) for s in xor.samples])

    def test_weight_model(self):
        cls = re.search(r"class WeightParams:(.*?)@property", self.network, re.S).group(1)
        vals = dict(re.findall(r"(\w+): (?:float|int) = ([\d.e]+)", cls))
        self.assertEqual(float(vals["R_series"]), BOARD.r_series)
        self.assertEqual(float(vals["R_pot_full"]), BOARD.r_pot)
        self.assertEqual(float(vals["R_wiper"]), BOARD.r_wiper)
        self.assertEqual(int(vals["N_taps"]), BOARD.max_tap)


@unittest.skipUnless(shutil.which("g++"), "g++ not found")
class OtherLayoutTest(unittest.TestCase):
    """Another layout (the V_LOW bias weights dropped, 14 left, and AND
    instead of XOR) generates C++ that compiles against the trainer, so the
    generator isn't tied to the XOR board."""

    def test_variant_compiles(self):
        b = copy.deepcopy(BOARD)
        b.name, b.ns, b.network_note = "AndVariant", "and_variant", "A 2-2-1 AND test layout"
        b.weights = [w for w in b.weights if w.a != "V_LOW"]
        b.functions = [f for f in b.functions if f.name == "AND"]  # one function: no picking
        gen.check(b)
        with tempfile.TemporaryDirectory() as d:
            # A copy of the core library with the variant's board map.
            src = os.path.join(d, "src")
            shutil.copytree(os.path.join(FW, "lib", "eqprop_core", "src"), src)
            header, source = gen.render(b, "a test layout")
            for name, text in (("board_map.h", header), ("board_map.cpp", source)):
                with open(os.path.join(src, name), "w") as fh:
                    fh.write(text)
            self.assertIn("kWeights[14]", source)
            self.assertIn("kSamples[4]", source)
            for f in sorted(os.listdir(src)):
                if not f.endswith(".cpp"):
                    continue
                r = subprocess.run(["g++", "-std=gnu++17", "-fsyntax-only", "-Wall", "-Wextra", "-I", src,
                                    "-I", os.path.join(FW, "test", "fake_avr"), os.path.join(src, f)],
                                   capture_output=True, text=True)
                self.assertEqual(0, r.returncode, f + ": " + r.stderr)
                self.assertNotIn("warning", r.stderr, f)

if __name__ == "__main__":
    unittest.main()
