# random_procedural.py - random 'always' blocks, functions, a memory and starting values.
# SPDX-License-Identifier: Apache-2.0
"""The designs of `run_random.py --procedural`. Every register and memory word has a starting
value, and nothing reads what may still be unassigned, so that no 'x' hides a difference."""

from __future__ import annotations

import random
from collections.abc import Callable
from dataclasses import dataclass

# 'V' and '1' may be a single bit, which has no [1:0] to write.
WIDE = ["W", "8", "W+2", "16", "40"]
WIDTHS = [*WIDE, "V", "1"]


@dataclass
class Block:
    """What the statements of one 'always' block may write and read."""
    targets: dict[str, str]  # name -> width, as written in the source
    reads: list[str]
    operator: str  # '=' or '<='
    value: Callable[[random.Random, int, list[str]], str]  # run_random.expression


def assignment(random_: random.Random, block: Block) -> str:
    name = random_.choice(list(block.targets))
    wide = [n for n, width in block.targets.items() if width in WIDE]
    kind = random_.randrange(7)
    value = block.value(random_, 2, block.reads)
    if kind == 0:
        return f"{name}[0] {block.operator} {value};"
    if kind == 1 and name in wide:
        return f"{name}[1:0] {block.operator} {value};"
    if kind == 2 and len(block.targets) > 1:
        first, second = random_.sample(list(block.targets), 2)
        return f"{{{first}, {second}}} {block.operator} {value};"
    if kind == 3:
        return f"{name} {block.operator} {name} {random_.choice(['+', '-', '^'])} {value};"
    if kind == 4:
        other = block.value(random_, 1, block.reads)
        return f"{name} {block.operator} mix({value}, {other});"
    return f"{name} {block.operator} {value};"


def case_statement(random_: random.Random, block: Block, depth: int) -> str:
    if random_.random() < 0.5:
        head = f"case ({random_.choice(['k[1:0]', '{f, m[0]}', 'a[1:0]'])})"
        labels = ["2'd0", "2'd1, 2'd2"]
    else:
        head = "casez (k[3:0])"
        labels = ["4'b1???", "4'b01??, 4'b0011"]
    items = [f"{label}: {statement(random_, block, depth - 1)}" for label in labels]
    items.append(f"default: {statement(random_, block, depth - 1)}")
    return f"{head} " + " ".join(items) + " endcase"


def statement(random_: random.Random, block: Block, depth: int) -> str:
    kind = random_.randrange(8) if depth > 0 else 0
    if kind == 1:
        test = block.value(random_, 2, block.reads)
        text = f"if ({test}) begin {statement(random_, block, depth - 1)} end"
        if random_.random() < 0.6:
            text += f" else {statement(random_, block, depth - 1)}"
        return text
    if kind == 2:
        return case_statement(random_, block, depth)
    if kind == 3:
        inner = " ".join(statement(random_, block, depth - 1) for _ in range(2))
        return f"begin {inner} end"
    if kind == 4:
        name = random_.choice(list(block.targets))
        if random_.random() < 0.5 and block.targets[name] in WIDE:
            return (f"for (i = 0; i < 2; i = i + 1) {name}[i] {block.operator} "
                    f"k[i + {random_.randrange(5)}] ^ {random_.choice(['f', 'm[0]', 'a[0]'])};")
        value = block.value(random_, 1, block.reads)
        return (f"for (i = 0; i < 4; i = i + 1) if (k[i]) "
                f"{name} {block.operator} {name} + {value};")
    return assignment(random_, block)


def start_value(random_: random.Random, width: str) -> str:
    """A constant of any size, for a register `width` bits wide."""
    number = random_.getrandbits(16)
    return random_.choice([f"{number}", f"'h{number:x}", f"16'h{number:x}",
                           f"{{({width}){{1'b1}}}}", f"-{number % 100}", "1'b1 << 3"])


def combinational(random_: random.Random, outputs: dict[str, str], inputs: list[str],
                  value: Callable[[random.Random, int, list[str]], str]) -> list[str]:
    """One 'always @*': everything gets a value first, from what is already assigned."""
    temps = {"t0": "W", "t1": "8"}
    reads = list(inputs)
    lines = ["    always @* begin : comb", "        integer i;"]
    for name in [*temps, *outputs]:
        lines.append(f"        {name} = {value(random_, 2, reads)};")
        reads.append(name)
    block = Block({**temps, **outputs}, reads, "=", value)
    lines += [f"        {statement(random_, block, 3)}" for _ in range(4)]
    return [*lines, "    end"]


def clocked(random_: random.Random, label: str, registers: dict[str, str], reads: list[str],
            value: Callable[[random.Random, int, list[str]], str], extra: str) -> list[str]:
    """One clocked block, with a temporary of its own that is set before it is read."""
    temp = f"u_{label}"
    lines = [f"    always @(posedge clk) begin : {label}", "        integer i;",
             f"        {temp} = {value(random_, 2, reads)};"]
    block = Block(registers, [*reads, temp], "<=", value)
    lines += [f"        {statement(random_, block, 3)}" for _ in range(3)]
    if extra:
        lines.append(f"        {extra}")
    return [*lines, "    end"]


def module(random_: random.Random, defaults: tuple[int, int],
           inputs: list[tuple[str, str, bool]],
           value: Callable[[random.Random, int, list[str]], str]) -> tuple[str, list[str]]:
    """The module under test, and the declarations of its outputs."""
    ports = [f"    input {'signed ' if signed else ''}[{width}-1:0] {name}"
             for name, width, signed in inputs] + ["    input clk"]
    combs = {f"y{i}": random_.choice(WIDTHS) for i in range(5)}
    regs = {f"r{i}": random_.choice(WIDTHS) for i in range(5)}
    declared = []
    starts = []
    for name, width in {**combs, **regs}.items():
        signed = "signed " if random_.random() < 0.3 else ""
        text = f"    output reg {signed}[{width}-1:0] {name}"
        if name in regs:
            if random_.random() < 0.6:
                text += f" = {start_value(random_, width)}"
            else:
                starts.append(f"    initial {name} = {start_value(random_, width)};")
        declared.append(text)
    declared.append("    output [7:0] rd")
    names = [name for name, _, _ in inputs]
    first = dict(list(regs.items())[:3])
    second = dict(list(regs.items())[3:])
    body = ["    reg [W-1:0] t0;", "    reg [7:0] t1;", "    reg [W-1:0] u_first;",
            "    reg [7:0] u_second;", "    reg [7:0] mem [0:3];", "    integer n;",
            "    function [W-1:0] mix(input [W-1:0] x, input [W-1:0] z);",
            "        mix = x[0] ? x + z : x ^ (z >> 1);", "    endfunction",
            f"    initial for (n = 0; n < 4; n = n + 1) mem[n] = 8'h{random_.randrange(64):x} * n;",
            *starts, "    assign rd = mem[k[1:0]];",
            *combinational(random_, combs, [*names, *regs], value)]
    write = f"if (f) mem[m[1:0]] <= {value(random_, 2, [*names, *regs])};"
    body += clocked(random_, "first", first, [*names, *regs, *combs], value, write)
    body += clocked(random_, "second", second, [*names, *regs, *combs], value, "")
    header = f"module sized #(parameter W = {defaults[0]}, parameter V = {defaults[1]}) (\n"
    text = header + ",\n".join(ports + declared) + "\n);\n" + "\n".join(body) + "\nendmodule\n"
    return text, declared
