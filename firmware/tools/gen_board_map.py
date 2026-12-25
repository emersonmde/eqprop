#!/usr/bin/env python3
"""Write the firmware's board map from a network description.

    python3 tools/gen_board_map.py [description.py] [--check]

The description (default tools/board_xor_revb1.py) is a Python file that
defines BOARD with the classes below. The script checks it, then writes
lib/eqprop_core/src/board_map.h and board_map.cpp, which the trainer
template already uses (network.h says what each field means). With
--check it writes nothing and exits 1 if either file differs from what it
would write, so a hand edit or a description change without a rerun shows
up as a failure.

Plain Python 3, no packages. The output is the same C++ as a hand-written
board map, so it costs nothing extra on the Nano.
"""
import argparse
import difflib
import importlib.util
import os
import re
import sys
from dataclasses import dataclass, field
from typing import List, Optional, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
SRC = os.path.join(FW, "lib", "eqprop_core", "src")
DEFAULT_DESC = os.path.join(HERE, "board_xor_revb1.py")


# ---------------- the description ----------------

@dataclass
class Pot:
    ref: str   # reference designator, "U6"
    cs: str    # chip-select net, "CS_POT1"
    pin: str   # Arduino pin, comment only ("D4")


@dataclass
class Dac:
    ref: str
    cs: str
    pin: str


@dataclass
class Source:
    """A voltage the network is driven from: follows an input (inverted for
    a complement line) or sits at the low or high rail."""
    name: str
    input: Optional[str] = None
    invert: bool = False
    level: Optional[str] = None  # "low" or "high" for a fixed source


@dataclass
class Node:
    name: str
    ain: int  # ADS1115 input that reads it


@dataclass
class Weight:
    name: str
    a: str     # terminal names
    b: str
    pot: str   # pot reference designator
    wiper: int  # 0 = P0, 1 = P1


@dataclass
class Pump:
    node: str
    dac: str   # "A" or "B"
    sign: int  # +1 or -1: prediction = sum(sign * V(node))


@dataclass
class Sample:
    bits: str      # input levels in input order, "01" = first 0, second 1
    target_mv: int


@dataclass
class Function:
    """One thing the board can be trained to do, and the input switch
    positions that pick it when training starts."""
    name: str       # printed on the serial log, "XOR"
    switches: str   # in input order, "10" = first switch 1, second 0
    samples: List[Sample]


@dataclass
class Board:
    name: str           # C++ board type, "XorRevB1"
    ns: str             # namespace for its tables, "xor_revb1"
    title: str
    network_note: str
    pots: List[Pot]
    dac: Dac
    adc_address: int
    inputs: List[str]
    sources: List[Source]
    divider_kohm: Tuple[float, float]  # (upper, lower) resistor of the rail divider
    nodes: List[Node]
    weights: List[Weight]
    pumps: List[Pump]
    functions: List[Function]  # one, or one for every switch position
    class_high_mv: int
    class_low_mv: int
    r_series: float
    r_wiper: float
    r_pot: float
    max_tap: int
    pump_ua_per_v: float
    dac_mv_per_code: float
    model_pump_swing_uv: int
    notes: str = ""     # board notes, copied into the header as a comment


def load(path):
    spec = importlib.util.spec_from_file_location("board_description", path)
    mod = importlib.util.module_from_spec(spec)
    sys.path.insert(0, HERE)
    try:
        spec.loader.exec_module(mod)
    finally:
        sys.path.remove(HERE)
    return mod.BOARD


# ---------------- checks ----------------

def limits():
    """The firmware's size limits, read from network.h so they can't drift."""
    with open(os.path.join(SRC, "network.h")) as fh:
        text = fh.read()
    out = {k: int(v) for k, v in re.findall(r"constexpr uint8_t (kMax\w+) = (\d+);", text)}
    for k in ("kMaxSources", "kMaxNodes", "kMaxNetWeights", "kMaxPumps", "kMaxSamples"):
        if k not in out:
            raise SystemExit("network.h has no %s" % k)
    return out


class DescriptionError(ValueError):
    pass


def check(b):
    """Raise DescriptionError on the first thing the firmware couldn't use."""
    lim = limits()

    def need(ok, msg):
        if not ok:
            raise DescriptionError(msg)

    def unique(names, what):
        seen = set()
        for n in names:
            need(n not in seen, "two %s named %s" % (what, n))
            seen.add(n)

    need(re.fullmatch(r"[A-Za-z_]\w*", b.name) and re.fullmatch(r"[a-z_]\w*", b.ns),
         "board name and namespace must be C++ identifiers")
    need(1 <= len(b.pots) <= 8, "1 to 8 pots (the DAC takes device index 8)")
    unique([p.ref for p in b.pots] + [b.dac.ref], "chips")
    need(1 <= len(b.inputs) <= 8, "1 to 8 inputs")
    unique(b.inputs, "inputs")
    need(len(b.sources) <= lim["kMaxSources"], "more than %d sources" % lim["kMaxSources"])
    need(1 <= len(b.nodes) <= lim["kMaxNodes"], "1 to %d nodes" % lim["kMaxNodes"])
    need(1 <= len(b.weights) <= lim["kMaxNetWeights"], "1 to %d weights" % lim["kMaxNetWeights"])
    need(1 <= len(b.pumps) <= lim["kMaxPumps"], "1 to %d pumps" % lim["kMaxPumps"])
    need(len(b.functions) in (1, 1 << len(b.inputs)),
         "1 function, or one for each of the %d switch positions" % (1 << len(b.inputs)))
    unique([f.name for f in b.functions], "functions")
    unique([f.switches for f in b.functions], "functions on switches")
    for f in b.functions:
        need(re.fullmatch(r"\w+", f.name), "function name %r must be letters and digits" % f.name)
        need(re.fullmatch("[01]{%d}" % len(b.inputs), f.switches),
             "function %s needs one 0/1 per input switch" % f.name)
        need(1 <= len(f.samples) <= lim["kMaxSamples"],
             "function %s: 1 to %d samples" % (f.name, lim["kMaxSamples"]))
        need(len(f.samples) == len(b.functions[0].samples), "functions with different sample counts")
    terminals = [s.name for s in b.sources] + [n.name for n in b.nodes]
    unique(terminals, "terminals")
    for t in terminals:
        need(re.fullmatch(r"[A-Za-z]\w*", t), "terminal name %r must be a C++ identifier" % t)
    for s in b.sources:
        if s.input is not None:
            need(s.input in b.inputs, "source %s follows unknown input %s" % (s.name, s.input))
            need(s.level is None, "source %s both follows an input and has a level" % s.name)
        else:
            need(s.level in ("low", "high"), "source %s needs an input or level low/high" % s.name)
            need(not s.invert, "fixed source %s can't be inverted" % s.name)
    unique([n.ain for n in b.nodes], "nodes on ADC input")
    for n in b.nodes:
        need(0 <= n.ain <= 3, "node %s: ADS1115 input must be 0..3" % n.name)
    unique([w.name for w in b.weights], "weights")
    used = set()
    pots = {p.ref for p in b.pots}
    nodes = {n.name for n in b.nodes}
    for w in b.weights:
        need(w.a in terminals and w.b in terminals, "weight %s joins an unknown terminal" % w.name)
        need(w.a != w.b, "weight %s joins %s to itself" % (w.name, w.a))
        need(w.a in nodes or w.b in nodes, "weight %s joins two sources" % w.name)
        need(w.pot in pots, "weight %s is on unknown pot %s" % (w.name, w.pot))
        need(w.wiper in (0, 1), "weight %s: wiper must be 0 or 1" % w.name)
        need((w.pot, w.wiper) not in used, "weight %s: %s wiper %d already used" % (w.name, w.pot, w.wiper))
        used.add((w.pot, w.wiper))
    unique([p.node for p in b.pumps], "pumps on node")
    unique([p.dac for p in b.pumps], "pumps on DAC channel")
    for p in b.pumps:
        need(p.node in nodes, "pump on unknown node %s" % p.node)
        need(p.dac in ("A", "B"), "pump DAC channel must be A or B")
        need(p.sign in (-1, 1), "pump sign must be +1 or -1")
    for f in b.functions:
        unique([s.bits for s in f.samples], "samples with inputs")
        for s in f.samples:
            need(re.fullmatch("[01]{%d}" % len(b.inputs), s.bits),
                 "sample %r needs one 0/1 per input" % s.bits)
            need(-32768 <= s.target_mv <= 32767, "sample target out of int16 range")
    need(b.class_high_mv > b.class_low_mv, "class_high_mv must be above class_low_mv")
    need(0 < b.max_tap <= 65535, "max_tap out of range")
    need(0 <= b.adc_address <= 0x7F, "I2C address out of range")
    need(min(b.divider_kohm) > 0, "divider resistors must be positive")


# ---------------- output ----------------

def flt(x):
    """A float literal the compiler reads back to the same value."""
    return repr(float(x)) + "f"


def bits_value(bits):
    """Input bits as the firmware holds them: first input in bit 0."""
    return sum(1 << i for i, c in enumerate(bits) if c == "1")


def sample_bits(b, s):
    return "0b" + format(bits_value(s.bits), "0%db" % len(b.inputs))


def rows(pairs, indent="    "):
    """Lines of '<code>  // <comment>' with the comments lined up."""
    w = max(len(code) for code, _ in pairs) + 2
    return "".join("%s%s// %s\n" % (indent, code.ljust(w), note) for code, note in pairs)


def render(b, desc="tools/board_xor_revb1.py"):
    """Return (header, source) text. desc names the description in the banner."""
    banner = ("// Generated by tools/gen_board_map.py from %s. Do not edit;\n"
              "// change the description and rerun the script.\n" % desc)
    terms = [s.name for s in b.sources] + [n.name for n in b.nodes]
    tidx = {t: i for i, t in enumerate(terms)}
    pot_idx = {p.ref: i for i, p in enumerate(b.pots)}
    ndev = len(b.pots) + 1
    pot_w = max(len(p.ref) for p in b.pots) + 1
    node_w = max(len(n.name) for n in b.nodes) + 1
    # In switch order, so the switch bits are the index.
    funcs = sorted(b.functions, key=lambda f: bits_value(f.switches))
    fn_w = max(len(f.name) for f in funcs) + 1
    nsamp = len(funcs[0].samples)
    hi, lo = b.divider_kohm
    tot = hi + lo

    h = []
    h.append(banner)
    h.append("//\n// Board map for the %s. This file holds only facts\n"
             "// about the board; Arduino pin numbers live in src/pins.h.\n" % b.title)
    h.append("#pragma once\n#include <stdint.h>\n\n#include \"network.h\"\n#include \"progmem.h\"\n\n"
             "namespace eqprop {\n\n")
    if b.notes:
        h.append("".join(("// " + l).rstrip() + "\n" for l in b.notes.strip("\n").splitlines()) + "\n")
    h.append("// SPI devices, in chip-select order: the MCP4251 pots, then the MCP4822\n// DAC.\n")
    h.append("enum Device : uint8_t {\n")
    dev = [("kPot%s = %d," % (p.ref, i), "%s, %s" % (p.cs, p.pin)) for i, p in enumerate(b.pots)]
    dev.append(("kDac%s = %d," % (b.dac.ref, len(b.pots)), "%s, %s" % (b.dac.cs, b.dac.pin)))
    h.append(rows(dev, "  ") + "};\n")
    h.append("constexpr uint8_t kNumPots = %d;\n" % len(b.pots))
    h.append("constexpr uint8_t kNumDevices = %d;\n" % ndev)
    h.append("constexpr uint8_t kNumWeights = %d;\n\n" % len(b.weights))
    h.append("// Reference designator of each pot, for reports.\n")
    h.append("extern const char kPotName[kNumPots][%d] EQ_PROGMEM;  // read with FlashStr{kPotName[i]}\n\n" % pot_w)
    h.append("// What each weight connects (pot and wiper are in the weight table):\n")
    for w in b.weights:
        h.append("//   %-4s %s -> %s\n" % (w.name, w.a, w.b))
    h.append("// Each weight is a resistor in series with one pot channel wired\n"
             "// W-to-B, so a higher tap gives a lower resistance.\n\n")
    h.append("// Nodes, in ADC read order.\n")
    h.append("enum Node : uint8_t { %s };\n" % ", ".join("k%s = %d" % (n.name, i) for i, n in enumerate(b.nodes)))
    h.append("constexpr uint8_t kNumNodes = %d;\n" % len(b.nodes))
    h.append("extern const char kNodeName[kNumNodes][%d] EQ_PROGMEM;  // read with FlashStr{kNodeName[i]}\n" % node_w)
    h.append("// Functions the board can train, indexed by the input switches when training\n"
             "// starts (bit 0 = first input).\n")
    h.append("constexpr uint8_t kNumFunctions = %d;\n" % len(funcs))
    h.append("extern const char kFunctionName[kNumFunctions][%d] EQ_PROGMEM;\n" % fn_w)
    h.append("constexpr uint8_t kAdsAddress = 0x%02X;\n\n" % b.adc_address)
    h.append("// MCP4822 channel of each pump (0 = A, 1 = B). Each Howland pump sources\n"
             "// %g uA per volt of DAC output into its node; %g mV per DAC code.\n" % (b.pump_ua_per_v, b.dac_mv_per_code))
    for p in b.pumps:
        h.append("constexpr uint8_t kDac%s = %d;  // DAC %s\n" % (p.node, "AB".index(p.dac), p.dac))
    h.append("\n// Rail levels as fractions of +5V, from the %gk / %gk divider.\n" % (hi, lo))
    h.append("constexpr float kVLowRatio = %s / %s;\n" % (flt(lo), flt(tot)))
    h.append("constexpr float kVHighRatio = %s / %s;\n\n" % (flt(hi), flt(tot)))
    h.append("// ---------------- the network on this board ----------------\n")
    h.append("// Tables in flash (board_map.cpp); see network.h for what each field means.\n")
    h.append("namespace %s {\n" % b.ns)
    h.append("extern const Source kSources[%d] EQ_PROGMEM;\n" % len(b.sources))
    h.append("extern const NetNode kNodes[%d] EQ_PROGMEM;\n" % len(b.nodes))
    h.append("extern const NetWeight kWeights[%d] EQ_PROGMEM;\n" % len(b.weights))
    h.append("extern const Pump kPumps[%d] EQ_PROGMEM;\n" % len(b.pumps))
    h.append("extern const Sample kSamples[%d] EQ_PROGMEM;  // each function's in turn\n" % (len(funcs) * nsamp))
    h.append("}  // namespace %s\n\n" % b.ns)
    h.append("// %s, as a board type (network.h).\n"
             "// Every size and constant is known to the compiler, so the trainer\n"
             "// built for it folds them into the code.\n" % b.network_note)
    h.append("struct %s {\n  static constexpr Network net() {\n    return Network{\n" % b.name)
    h.append("        %d, %d, %d, %d, %d, %d, %d,  // inputs, sources, nodes, weights, pumps, samples, functions\n"
             % (len(b.inputs), len(b.sources), len(b.nodes), len(b.weights), len(b.pumps), nsamp, len(funcs)))
    h.append("        {0}::kSources, {0}::kNodes, {0}::kWeights,\n        {0}::kPumps, {0}::kSamples,\n".format(b.ns))
    h.append("        kVLowRatio, kVHighRatio,\n")
    h.append("        %d, %d,  // class thresholds on the prediction, mV\n" % (b.class_high_mv, b.class_low_mv))
    h.append("        %s, %s, %s, %d,  // series R, wiper R, pot R, max tap\n"
             % (flt(b.r_series), flt(b.r_wiper), flt(b.r_pot), b.max_tap))
    h.append("        %se-6f * %se-3f,  // pump A per DAC code\n" % (repr(float(b.pump_ua_per_v)), repr(float(b.dac_mv_per_code))))
    h.append("        %d,  // self-test pump swing from the circuit model, uV\n" % b.model_pump_swing_uv)
    h.append("    };\n  }\n};\n\n")
    h.append("// The board this firmware is built for.\nusing TargetBoard = %s;\n\n}  // namespace eqprop\n" % b.name)

    c = []
    c.append(banner)
    c.append("#include \"board_map.h\"\n\n#include \"drivers.h\"\n\nnamespace eqprop {\n\n")
    c.append("const char kPotName[kNumPots][%d] EQ_PROGMEM = {%s};\n" % (pot_w, ", ".join('"%s"' % p.ref for p in b.pots)))
    c.append("const char kNodeName[kNumNodes][%d] EQ_PROGMEM = {%s};\n" % (node_w, ", ".join('"%s"' % n.name for n in b.nodes)))
    c.append("const char kFunctionName[kNumFunctions][%d] EQ_PROGMEM = {%s};\n\n"
             % (fn_w, ", ".join('"%s"' % f.name for f in funcs)))
    c.append("// ---------------- %s ----------------\n//\n" % b.network_note)
    c.append("// Terminals: %s.\n" % ", ".join("%d %s" % (i, t) for i, t in enumerate(terms)))
    c.append("// The sizes and constants are in %s::net() (board_map.h).\n" % b.name)
    c.append("namespace %s {\n" % b.ns)
    c.append("const Source kSources[%d] EQ_PROGMEM = {\n" % len(b.sources))
    src = []
    for s in b.sources:
        if s.input is not None:
            row = "{%d, %d, 0}," % (b.inputs.index(s.input), 1 if s.invert else 0)
        else:
            row = "{-1, 0, %d}," % (1 if s.level == "high" else 0)
        src.append((row, s.name))
    c.append(rows(src))
    c.append("};\n")
    c.append("const NetNode kNodes[%d] EQ_PROGMEM = {\n" % len(b.nodes))
    c.append(rows([("{ads1115::kAin%d}," % n.ain, n.name) for n in b.nodes]))
    c.append("};\n")
    c.append("const NetWeight kWeights[%d] EQ_PROGMEM = {\n" % len(b.weights))
    c.append(rows([("{kPot%s, %d, %d, %d}," % (w.pot, w.wiper, tidx[w.a], tidx[w.b]),
                    "%s %s->%s" % (w.name, w.a, w.b)) for w in b.weights]))
    c.append("};\n")
    c.append("const Pump kPumps[%d] EQ_PROGMEM = {\n" % len(b.pumps))
    node_idx = {n.name: i for i, n in enumerate(b.nodes)}
    c.append(rows([("{%d, kDac%s, %+d}," % (node_idx[p.node], p.node, p.sign),
                    "DAC %s into %s" % (p.dac, p.node)) for p in b.pumps]))
    c.append("};\n")
    c.append("// Prediction = %s.\n" % " ".join(
        ("+ " if p.sign > 0 else "- ") + p.node for p in b.pumps).lstrip("+ "))
    c.append("const Sample kSamples[%d] EQ_PROGMEM = {\n" % (len(funcs) * nsamp))
    c.append(rows([("{%s, %d}," % (sample_bits(b, s), s.target_mv),
                    "%s, %s = %s" % (f.name, "".join(b.inputs), s.bits)) for f in funcs for s in f.samples]))
    c.append("};\n}  // namespace %s\n\n" % b.ns)
    c.append("// The same description as a flash struct, for code that takes the network\n"
             "// at run time (self-test, EEPROM store, simulator).\n"
             "const Network kBoardNetwork EQ_PROGMEM = TargetBoard::net();\n\n}  // namespace eqprop\n")
    return "".join(h), "".join(c)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("description", nargs="?", default=DEFAULT_DESC)
    ap.add_argument("--check", action="store_true", help="fail if the files differ; write nothing")
    ap.add_argument("--out", default=SRC, help="directory for board_map.h/.cpp (default: the firmware's)")
    args = ap.parse_args(argv)
    board = load(args.description)
    try:
        check(board)
    except DescriptionError as e:
        print("gen_board_map: %s: %s" % (args.description, e), file=sys.stderr)
        return 2
    desc = os.path.relpath(os.path.abspath(args.description), FW).replace(os.sep, "/")
    header, source = render(board, desc)
    bad = 0
    for name, text in (("board_map.h", header), ("board_map.cpp", source)):
        path = os.path.join(args.out, name)
        if args.check:
            old = ""
            if os.path.exists(path):
                with open(path) as fh:
                    old = fh.read()
            if old != text:
                bad = 1
                print("gen_board_map: %s differs from the description:" % path, file=sys.stderr)
                sys.stderr.writelines(list(difflib.unified_diff(
                    old.splitlines(True), text.splitlines(True), path, "generated"))[:40])
        else:
            with open(path, "w") as fh:
                fh.write(text)
    if args.check and not bad:
        print("gen_board_map: board_map.h and board_map.cpp match %s" % os.path.basename(args.description))
    return bad


if __name__ == "__main__":
    sys.exit(main())
