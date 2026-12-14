#!/usr/bin/env python3
# run_random.py - random expressions over parameter-sized signals, simulated in both languages.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_random.py <hdlbridge> [--seeds N] [--first S] [--std93]

Each seed makes a module of random expressions, instantiates it at several widths, converts it
and compares Icarus with GHDL on random inputs. A design that hdlbridge refuses, or whose VHDL
refuses a width at elaboration because it couldn't keep it open, is counted, not failed.
Needs `iverilog`, `vvp` and `ghdl` on PATH.
"""

from __future__ import annotations

import argparse
import random
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "equiv"))
import run_equiv_v  # noqa: E402
import run_sim  # noqa: E402
import simulate  # noqa: E402

# (W, V) per instance, the first being the default. The converter keeps the defaults' answer to
# "which of two widths is larger" and checks it at elaboration, so a group stays between the
# same literal and output widths (1, 3, 4, 8, 12, 16, 32, 34, 40).
GROUPS = [[(13, 5), (14, 7), (13, 6)], [(5, 2), (6, 3), (5, 3)], [(35, 9), (37, 10), (36, 9)],
          [(2, 2), (2, 1), (2, 2)]]
INPUTS = [("a", "W", False), ("b", "W", False), ("s", "W", True), ("t", "W", True),
          ("c", "V", False), ("k", "8", False), ("m", "8", True), ("f", "1", False)]
OUTPUTS = 10
VALUES = 60


def literal(random_: random.Random) -> str:
    width = random_.choice([1, 3, 4, 8, 12, 32, 34])
    signed = "s" if random_.random() < 0.3 else ""
    if random_.random() < 0.15:
        return str(random_.randrange(20))
    value = random_.choice([0, 1, (1 << width) - 1, random_.getrandbits(width)])
    return f"{width}'{signed}h{value:x}"


def expression(random_: random.Random, depth: int) -> str:
    if depth <= 0 or random_.random() < 0.25:
        if random_.random() < 0.3:
            return literal(random_)
        return random_.choice([name for name, _, _ in INPUTS])

    def part() -> str:
        return expression(random_, depth - 1)

    kind = random_.randrange(12)
    if kind == 0:
        return f"({part()} {random_.choice(['+', '-', '*'])} {part()})"
    if kind == 1:
        return f"({part()} {random_.choice(['&', '|', '^', '~^'])} {part()})"
    if kind == 2:
        return f"({random_.choice(['~', '-', '!', '&', '|', '^', '~&', '~|'])}({part()}))"
    if kind == 3:
        return f"({part()} {random_.choice(['==', '!=', '<', '<=', '>', '>='])} {part()})"
    if kind == 4:
        return f"({part()} {random_.choice(['<<', '>>', '>>>'])} {random_.randrange(6)})"
    if kind == 5:
        return f"({part()} {random_.choice(['<<', '>>', '>>>'])} c)"
    if kind == 6:
        return f"({part()} ? {part()} : {part()})"
    if kind == 7:
        return f"{random_.choice(['$signed', '$unsigned'])}({part()})"
    if kind == 8:
        return f"({part()} {random_.choice(['&&', '||'])} {part()})"
    if kind == 9:
        return "{" + random_.choice(["a, b", "s, f", "c, k", "f, a, m"]) + "}"
    if kind == 10:
        return "{" + str(random_.randrange(1, 4)) + "{" + random_.choice(["f", "m", "k"]) + "}}"
    return random_.choice(["k[5:2]", "m[0]", "a[0]", "s[W-1]", "a[1:0]", "{f, k[7]}"])


def design(seed: int) -> str:
    random_ = random.Random(seed)
    widths = GROUPS[seed % len(GROUPS)]
    ports = [f"    input {'signed ' if signed else ''}[{width}-1:0] {name}"
             for name, width, signed in INPUTS]
    body = []
    for i in range(OUTPUTS):
        width = random_.choice(["W", "W", "V", "8", "1", "W+2", "16", "40"])
        signed = "signed " if random_.random() < 0.3 else ""
        ports.append(f"    output {signed}[{width}-1:0] y{i}")
        body.append(f"    assign y{i} = {expression(random_, 3)};")
    header = f"module sized #(parameter W = {widths[0][0]}, parameter V = {widths[0][1]}) (\n"
    sized = (header + ",\n".join(ports)
             + "\n);\n" + "\n".join(body) + "\nendmodule\n")

    top_ports = ["    input [39:0] a, b, s, t", "    input [15:0] c", "    input [7:0] k, m", "    input f"]
    instances = []
    for number, (w, v) in enumerate(widths):
        connections = [f".a(a[{w - 1}:0])", f".b(b[{w - 1}:0])", f".s(s[{w - 1}:0])",
                       f".t(t[{w - 1}:0])", f".c(c[{v - 1}:0])", ".k(k)", ".m(m)", ".f(f)"]
        for i in range(OUTPUTS):
            declared = next(p for p in ports if p.endswith(f" y{i}"))
            width = eval(declared[declared.index("[") + 1:declared.index("-1:0]")],  # noqa: S307
                         {"__builtins__": {}}, {"W": w, "V": v})
            top_ports.append(f"    output [{width - 1}:0] y{i}_{number}")
            connections.append(f".y{i}(y{i}_{number})")
        instances.append(f"    sized #(.W({w}), .V({v})) u{number} ({', '.join(connections)});")
    top = "module top (\n" + ",\n".join(top_ports) + "\n);\n" + "\n".join(instances)
    return sized + "\n" + top + "\nendmodule\n"


def run_seed(binary: Path, seed: int, options: list[str]) -> tuple[str, str]:
    """One of 'same', 'refused' or 'DIFFERS', with what was found."""
    with tempfile.TemporaryDirectory(prefix=f"hb_random_{seed}_") as tmp_str:
        tmp = Path(tmp_str)
        (tmp / "design.v").write_text(design(seed))
        try:
            converted = run_equiv_v.convert(binary, [tmp / "design.v"], tmp / "out", options)
        except RuntimeError as problem:
            text = str(problem)
            return ("refused", text) if "error:" in text else ("DIFFERS", text)
        files = run_equiv_v.analysis_order(converted)
        top = next(f for f in files if f.stem == "top")
        ports = run_sim.ports_of(top.read_text(), "top")
        shown = [p for p in ports if p.mode != "in"]
        cycles = run_sim.stimulus(ports, seed)[:VALUES]
        (tmp / "tb.v").write_text(run_sim.verilog_bench("top", ports, cycles, {}, shown))
        (tmp / "tb.vhd").write_text(run_sim.vhdl_bench("top", ports, cycles, {}, shown))
        try:
            gold = simulate.run_verilog(tmp, ["design.v", "tb.v"])
        except RuntimeError as problem:
            return "refused", f"Icarus: {problem}"
        vhdl = [str(f.relative_to(tmp)) for f in files] + ["tb.vhd"]
        try:
            gate = simulate.run_vhdl(tmp, vhdl, "tb")
        except RuntimeError as problem:
            text = str(problem)
            return ("refused" if "don't suit" in text else "DIFFERS"), text
        difference = simulate.first_difference(gold, gate)
        if difference:
            names = [p.plain for p in shown]
            lines = difference.split("\n")
            values = [line.split("@")[1].split() for line in lines if "@" in line]
            if len(values) == 2:
                bad = [f"{n}: Verilog {g} VHDL {v}" for n, g, v in zip(names, *values)
                       if len(g) != len(v) or any(a != b and a != "x" for a, b in zip(g, v))]
                difference = "; ".join(bad[:3])
            return "DIFFERS", difference
    return "same", ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("--seeds", type=int, default=50, help="how many designs")
    parser.add_argument("--first", type=int, default=1, help="the first seed")
    parser.add_argument("--std93", action="store_true", help="convert to VHDL-93")
    args = parser.parse_args()
    options = ["--std", "93"] if args.std93 else []
    counts = {"same": 0, "refused": 0, "DIFFERS": 0}
    for seed in range(args.first, args.first + args.seeds):
        verdict, detail = run_seed(args.binary.resolve(), seed, options)
        counts[verdict] += 1
        if verdict != "same":
            tail = detail.strip().split("\n")
            shown = next((line for line in tail if "error" in line), detail)
            print(f"seed {seed}: {verdict}: {shown[:400]}", flush=True)
    print(f"{counts['same']} alike, {counts['refused']} refused, {counts['DIFFERS']} differ")
    return 1 if counts["DIFFERS"] else 0


if __name__ == "__main__":
    sys.exit(main())
