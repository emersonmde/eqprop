#!/usr/bin/env python3
"""Plot EqProp training runs from the board's serial output.

Reads the CASES/EPOCH lines the firmware prints while training (README,
"Training log") from a saved log or straight from the Nano's serial port,
and plots the loss and the four case outputs over epochs.

  python3 tools/plot_training.py run.log              plot the last run in a log
  python3 tools/plot_training.py run.log --run 1      plot the first run
  python3 tools/plot_training.py run.log --out run.png   save instead of showing
  python3 tools/plot_training.py run.log --summary    text only, no plot
  python3 tools/plot_training.py --port /dev/cu.usbserial-XXXX [--train]
        read the Nano live, save everything to a log, redraw after each
        epoch; press SW3 to train, or --train sends "t" once the board is
        ready; Ctrl-C to quit

Needs matplotlib for plots and pyserial for --port:
  pip3 install matplotlib pyserial
"""
import argparse
import datetime
import sys
from dataclasses import dataclass, field
from typing import List, Optional


# What the switches can pick: answers for inputs 00, 01, 10, 11. A run's
# CASES line has them, so logs from before the FUNCTION line are named too.
FUNCTIONS = {"0110": "XOR", "0001": "AND", "0111": "OR", "1110": "NAND"}


@dataclass
class Case:
    label: str        # input bits, input 1 first ("01" = X1 0, X2 1)
    target_mv: int

    @property
    def expect_high(self) -> bool:
        return self.target_mv > 0


@dataclass
class Epoch:
    epoch: int
    loss: float       # V^2
    settle_ms: int
    averaging: int
    nudge_na: int
    out_mv: List[float]
    ok: List[bool]

    @property
    def all_ok(self) -> bool:
        return all(self.ok)


@dataclass
class Run:
    high_mv: int = 163
    low_mv: int = 132
    margin_mv: int = 20
    cases: List[Case] = field(default_factory=list)
    epochs: List[Epoch] = field(default_factory=list)
    restarts: List[int] = field(default_factory=list)  # epochs where a stalled try started again
    result: Optional[str] = None   # PASS, STOPPED, FAIL,<reason>; None while running

    @property
    def function(self) -> Optional[str]:
        """XOR, AND, OR or NAND, from the cases; None for anything else."""
        want = {c.label: "1" if c.expect_high else "0" for c in self.cases}
        return FUNCTIONS.get("".join(want.get(x, "?") for x in ("00", "01", "10", "11")))


class LogParser:
    """Feed lines one at a time; runs collects every run seen so far."""

    def __init__(self):
        self.runs: List[Run] = []

    def feed(self, line: str) -> Optional[str]:
        """Parse one line. Returns "run", "epoch", "restart" or "done" when it changed a run."""
        line = line.strip()
        f = line.split(",")
        if f[0] == "CASES" and len(f) >= 4:
            run = Run(int(f[1]), int(f[2]), int(f[3]))
            for c in f[4:]:
                label, target = c.split(":")
                run.cases.append(Case(label, int(target)))
            self.runs.append(run)
            return "run"
        if f[0] == "EPOCH" and len(f) >= 6 and self.runs:
            run = self.runs[-1]
            vals = f[6:]
            if len(vals) % 2:
                return None  # a line cut off mid-way
            ep = Epoch(int(f[1]), float(f[2]), int(f[3]), int(f[4]), int(f[5]),
                       [float(v) for v in vals[0::2]], [v == "1" for v in vals[1::2]])
            run.epochs.append(ep)
            return "epoch"
        if line.startswith("TRAIN,restart,") and len(f) >= 4 and self.runs:
            self.runs[-1].restarts.append(int(f[2]))
            return "restart"
        if line.startswith("TRAIN,done,") and self.runs:
            self.runs[-1].result = ",".join(f[3:])
            return "done"
        return None


def parse_lines(lines) -> List[Run]:
    p = LogParser()
    for line in lines:
        try:
            p.feed(line)
        except ValueError:
            pass  # garbled serial line: skip it
    return p.runs


def summary(run: Run, index: int) -> str:
    name = f"{run.function}, " if run.function else ""
    out = [f"run {index}: {name}{len(run.epochs)} epochs, result {run.result or 'still running'}"]
    if run.epochs:
        e = run.epochs[-1]
        first_ok = next((x.epoch for x in run.epochs if x.all_ok), None)
        out.append(f"  settle {e.settle_ms} ms, averaging {e.averaging}, nudge {e.nudge_na} nA")
        out.append(f"  loss {run.epochs[0].loss:.4f} -> {e.loss:.4f} V^2"
                   + (f", all four right first at epoch {first_ok}" if first_ok else ""))
        if run.restarts:
            out.append("  stuck, started again from fresh weights at epoch "
                       + ", ".join(str(x) for x in run.restarts))
        for c, v, ok in zip(run.cases, e.out_mv, e.ok):
            want = f"> {run.high_mv + run.margin_mv}" if c.expect_high else f"< {run.low_mv - run.margin_mv}"
            out.append(f"  X1={c.label[0]} X2={c.label[1:] or '-'}: {v:7.1f} mV (want {want}) "
                       + ("right" if ok else "wrong"))
    return "\n".join(out)


def draw(fig, run: Run, title: str):
    fig.clf()
    ax_loss, ax_out = fig.subplots(2, 1, sharex=True, gridspec_kw={"height_ratios": [1, 2]})
    ep = [e.epoch for e in run.epochs]
    ax_loss.plot(ep, [max(e.loss, 1e-9) for e in run.epochs], color="black", lw=1.2)
    ax_loss.set_yscale("log")
    ax_loss.set_ylabel("loss (V²)")
    ax_loss.grid(True, which="both", alpha=0.3)
    # Settings normally stay put; mark any epoch where they change.
    for a, b in zip(run.epochs, run.epochs[1:]):
        if (a.settle_ms, a.averaging, a.nudge_na) != (b.settle_ms, b.averaging, b.nudge_na):
            for ax in (ax_loss, ax_out):
                ax.axvline(b.epoch, color="grey", ls=":", lw=1)
            ax_loss.annotate(f"{b.settle_ms} ms / avg {b.averaging} / {b.nudge_na} nA",
                             (b.epoch, ax_loss.get_ylim()[1]), fontsize=7, va="top")

    # A stalled try started again from fresh weights here.
    for x in run.restarts:
        for ax in (ax_loss, ax_out):
            ax.axvline(x, color="tab:red", ls="--", lw=1)
        ax_loss.annotate("fresh start", (x, ax_loss.get_ylim()[0]), fontsize=7, va="bottom",
                         color="tab:red")

    colors = ["tab:blue", "tab:orange", "tab:green", "tab:red", "tab:purple", "tab:brown"]
    for i, c in enumerate(run.cases):
        col = colors[i % len(colors)]
        ys = [e.out_mv[i] for e in run.epochs]
        name = f"X1={c.label[0]} X2={c.label[1:]} (want {'1' if c.expect_high else '0'})"
        ax_out.plot(ep, ys, color=col, lw=1.2, ls="-" if c.expect_high else "--", label=name)
        wrong = [(x, y) for x, y, e in zip(ep, ys, run.epochs) if not e.ok[i]]
        if wrong:
            ax_out.scatter(*zip(*wrong), color=col, marker="x", s=14, lw=1)
    ax_out.axhspan(run.high_mv, run.high_mv + run.margin_mv, color="tab:green", alpha=0.08)
    ax_out.axhspan(run.low_mv - run.margin_mv, run.low_mv, color="tab:red", alpha=0.08)
    ax_out.axhline(run.high_mv, color="tab:green", lw=0.8, ls=":")
    ax_out.axhline(run.low_mv, color="tab:red", lw=0.8, ls=":")
    ax_out.set_ylabel("output YP - YN (mV)")
    ax_out.set_xlabel("epoch")
    ax_out.grid(True, alpha=0.3)
    ax_out.legend(fontsize=8, loc="best", title="x = wrong that epoch", title_fontsize=7)
    last = run.epochs[-1] if run.epochs else None
    settings = (f"settle {last.settle_ms} ms, avg {last.averaging}, nudge {last.nudge_na} nA"
                if last else "")
    name = f", {run.function}" if run.function else ""
    fig.suptitle(f"{title}{name}: {run.result or 'training'}  ({settings})", fontsize=10)
    fig.tight_layout()


def pick(runs: List[Run], which: Optional[int]) -> int:
    if not runs:
        sys.exit("no training run in the log (no CASES line); was it saved while training?")
    if which is None:
        return len(runs)
    if not 1 <= which <= len(runs):
        sys.exit(f"--run {which}: the log has {len(runs)} run(s)")
    return which


def from_file(args):
    with open(args.log, encoding="utf-8", errors="replace") as fh:
        runs = parse_lines(fh)
    n = pick(runs, args.run)
    run = runs[n - 1]
    print(summary(run, n))
    if args.summary:
        return
    import matplotlib
    if args.out:
        matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig = plt.figure(figsize=(9, 6.5))
    draw(fig, run, f"run {n} of {len(runs)}")
    if args.out:
        fig.savefig(args.out, dpi=120)
        print(f"saved {args.out}")
    else:
        plt.show()


def from_port(args):
    try:
        import serial
    except ImportError:
        sys.exit("reading the port needs pyserial: pip3 install pyserial")
    import matplotlib.pyplot as plt
    save = args.save or datetime.datetime.now().strftime("training-%Y%m%d-%H%M%S.log")
    parser = LogParser()
    dirty = False
    plt.ion()
    fig = plt.figure(figsize=(9, 6.5))
    print(f"reading {args.port} at 115200 baud, saving to {save}; Ctrl-C to quit")
    with serial.Serial(args.port, 115200, timeout=0.2) as port, open(save, "a", encoding="utf-8") as log:
        try:
            while True:
                raw = port.readline()
                if raw:
                    line = raw.decode("ascii", errors="replace").rstrip("\r\n")
                    print(line)
                    log.write(line + "\n")
                    log.flush()
                    try:
                        what = parser.feed(line)
                    except ValueError:
                        what = None
                    # Opening the port restarts the Nano; it is ready for
                    # commands once it reports its saved weights.
                    if args.train and line.startswith("WEIGHTS,") and not parser.runs:
                        port.write(b"t")
                        print("(sent t: training)")
                    if what in ("epoch", "restart", "done") and parser.runs[-1].epochs:
                        dirty = True
                    if what == "done":
                        print(summary(parser.runs[-1], len(parser.runs)))
                # Redraw once the lines waiting have been read (a redraw
                # takes longer than an epoch's line takes to arrive).
                if dirty and not port.in_waiting:
                    draw(fig, parser.runs[-1], f"run {len(parser.runs)}")
                    dirty = False
                plt.pause(0.01)
        except KeyboardInterrupt:
            print(f"\nsaved {save}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log", nargs="?", help="saved serial log")
    ap.add_argument("--port", help="read the Nano's serial port live instead")
    ap.add_argument("--train", action="store_true", help="with --port: start training once the board is ready")
    ap.add_argument("--save", help="with --port: log file to write (default training-<time>.log)")
    ap.add_argument("--run", type=int, help="which run in the log, from 1 (default: the last)")
    ap.add_argument("--out", help="save the plot to this file (png, pdf, svg) instead of showing it")
    ap.add_argument("--summary", action="store_true", help="print the summary only, no plot")
    args = ap.parse_args(argv)
    if args.port:
        from_port(args)
    elif args.log:
        from_file(args)
    else:
        ap.error("give a log file or --port")


if __name__ == "__main__":
    main()
