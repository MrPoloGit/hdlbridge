#!/usr/bin/env python3
# run_sim.py - Verilog and its converted VHDL, simulated side by side on the same stimulus.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_sim.py <hdlbridge> [case ...]   (needs `iverilog`, `vvp` and `ghdl` on PATH)
Same random inputs to Icarus and GHDL; outputs must agree and planted bugs show. A test, no proof.
`// sim: release <inout> while [!]<input>` and `// sim: ignore <output>` steer the bench."""

from __future__ import annotations

import argparse
import ast
import random
import re
import shutil
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "equiv"))
import run_equiv_v  # noqa: E402
import simulate  # noqa: E402

CYCLES = 300
CLOCK = "clk"


@dataclass
class Port:
    name: str  # as VHDL writes it
    plain: str  # as Verilog does
    mode: str
    kind: str  # std_logic, std_logic_vector or signed
    width: int


def evaluate(text: str, generics: dict[str, int]) -> int:
    """An integer expression of the output's: numbers, generics, + - * / and parentheses."""
    def value(node: ast.expr) -> int:
        if isinstance(node, ast.Constant) and isinstance(node.value, int):
            return node.value
        if isinstance(node, ast.Name):
            return generics[node.id]
        if isinstance(node, ast.BinOp):
            left, right = value(node.left), value(node.right)
            if isinstance(node.op, ast.Add):
                return left + right
            if isinstance(node.op, ast.Sub):
                return left - right
            if isinstance(node.op, ast.Mult):
                return left * right
            if isinstance(node.op, ast.Div):
                return left // right
        raise RuntimeError(f"can't work out the width {text!r}")

    return value(ast.parse(text, mode="eval").body)


def ports_of(vhdl: str, top: str) -> list[Port]:
    entity = re.search(rf"entity \\?{top}\\? is\n(.*?)\nend entity;", vhdl, re.S)
    if not entity:
        raise RuntimeError(f"no entity {top} in the output")
    ports = []
    generics = {name: int(value) for name, value in
                re.findall(r"^\s*(\w+) : integer := (\d+)", entity[1], re.M)}
    pattern = re.compile(r"^\s*(\\[^\\]+\\|\w+) : (in|out|inout) (\w+)(?:\((.+) downto (.+?)\))?"
                         r"(?: :=[^;]*)?;?(?: --.*)?$")
    for line in entity[1].split("\n"):
        found = pattern.match(line)
        if found:
            name, mode, kind, high, low = found.groups()
            width = evaluate(high, generics) - evaluate(low, generics) + 1 if high else 1
            ports.append(Port(name, name.strip("\\"), mode, kind, width))
    return ports


def stimulus(ports: list[Port], seed: int) -> list[dict[str, str]]:
    generator = random.Random(seed)
    cycles = []
    for _ in range(CYCLES):
        values = {}
        for port in ports:
            if port.mode == "out" or port.plain == CLOCK:
                continue
            # Small values and all-ones too, so that comparisons and carries are exercised.
            choice = generator.randrange(8)
            value = (generator.randrange(3) if choice == 0 else
                     (1 << port.width) - 1 if choice == 1 else generator.getrandbits(port.width))
            values[port.plain] = format(value % (1 << port.width), f"0{port.width}b")
        cycles.append(values)
    return cycles


def escaped(name: str) -> str:
    """As a Verilog escaped identifier, so that no name is taken for a keyword."""
    return f"\\{name} "


def verilog_bench(top: str, ports: list[Port], cycles: list[dict[str, str]],
                  releases: dict[str, tuple[str, str]], shown: list[Port]) -> str:
    lines = ["module tb;"]
    for port in ports:
        kind = "reg" if port.mode == "in" else "wire"
        # Declared with its value, the clock makes no edge at time zero.
        start = " = 0" if port.plain == CLOCK else ""
        lines.append(f"  {kind} [{port.width - 1}:0] {escaped(port.plain)}{start};")
        if port.mode == "inout":
            lines.append(f"  reg [{port.width - 1}:0] {port.plain}_drive;")
            negated, released = releases[port.plain]
            lines.append(f"  assign {escaped(port.plain)} = {negated}{escaped(released)} ? "
                         f"{{{port.width}{{1'bz}}}} : {port.plain}_drive;")
    connections = ", ".join(f".{escaped(p.plain)}({escaped(p.plain)})" for p in ports)
    lines.append(f"  {top} dut({connections});")
    outputs = [escaped(p.plain) for p in shown]
    show = f'$display("@{" ".join(["%b"] * len(outputs))}", {", ".join(outputs)});'
    has_clock = any(p.plain == CLOCK for p in ports)
    lines.append("  initial begin")
    for values in cycles:
        for port in ports:
            if port.plain in values:
                target = (port.plain + "_drive" if port.mode == "inout" else escaped(port.plain))
                lines.append(f"    {target} = {port.width}'b{values[port.plain]};")
        lines.append(f"    #5; {show}")
        if has_clock:
            lines.append(f"    {escaped(CLOCK)} = 1; #5; {show} {escaped(CLOCK)} = 0;")
    lines += ["    $finish;", "  end", "endmodule", ""]
    return "\n".join(lines)


def literal(port: Port, bits: str) -> str:
    return f"'{bits}'" if port.kind == "std_logic" else f'"{bits}"'


def vhdl_bench(top: str, ports: list[Port], cycles: list[dict[str, str]],
               releases: dict[str, tuple[str, str]], shown: list[Port]) -> str:
    lines = ["library ieee;", "use ieee.std_logic_1164.all;", "use ieee.numeric_std.all;",
             "use std.textio.all;", "entity tb is end entity;", "architecture bench of tb is"]
    for port in ports:
        kind = port.kind if port.kind == "std_logic" else f"{port.kind}({port.width - 1} downto 0)"
        start = " := '0'" if port.plain == CLOCK else ""
        lines.append(f"  signal {port.name} : {kind}{start};")
        if port.mode == "inout":
            lines.append(f"  signal {port.plain}_drive : {kind};")
    lines.append("begin")
    connections = ", ".join(f"{p.name} => {p.name}" for p in ports)
    lines.append(f"  dut : entity work.{top} port map ({connections});")
    by_name = {p.plain: p for p in ports}
    for port in ports:
        if port.mode == "inout":
            negated, released = releases[port.plain]
            level = "'0'" if negated else "'1'"
            none = "'Z'" if port.kind == "std_logic" else "(others => 'Z')"
            lines.append(f"  {port.name} <= {none} when {by_name[released].name} = {level} "
                         f"else {port.plain}_drive;")
    show = ["    write(row, string'(\"@\"));"]
    for number, port in enumerate(shown):
        if number:
            show.append("    write(row, string'(\" \"));")
        value = port.name if port.kind == "std_logic" else f"std_logic_vector({port.name})"
        show.append(f"    write(row, to_string({value}));")
    show.append("    writeline(output, row);")
    has_clock = any(p.plain == CLOCK for p in ports)
    lines.append("  process is")
    lines.append("    variable row : line;")
    lines.append("    procedure show is")
    lines.append("    begin")
    lines += ["  " + line for line in show]
    lines.append("    end procedure;")
    lines.append("  begin")
    for values in cycles:
        for port in ports:
            if port.plain in values:
                target = f"{port.plain}_drive" if port.mode == "inout" else port.name
                lines.append(f"    {target} <= {literal(port, values[port.plain])};")
        lines.append("    wait for 5 ns; show;")
        if has_clock:
            lines.append(f"    {by_name[CLOCK].name} <= '1'; wait for 5 ns; show; "
                         f"{by_name[CLOCK].name} <= '0';")
    lines += ["    wait;", "  end process;", "end architecture;", ""]
    return "\n".join(lines)


def run_case(binary: Path, name: str, sources: list[Path], extra: list[str], data: list[Path],
             bug: list[str]) -> list[str]:
    with tempfile.TemporaryDirectory(prefix=f"hb_sim_{name}_") as tmp_str:
        tmp = Path(tmp_str)
        for source in [*sources, *data]:
            shutil.copy(source, tmp / source.name)
        outdir = tmp / "out"
        converted = run_equiv_v.convert(binary, [tmp / s.name for s in sources], outdir, extra)
        files = run_equiv_v.analysis_order(converted)
        top_file = next(f for f in files if f.stem.strip("\\") == name)
        ports = ports_of(top_file.read_text(), name)
        text = "".join(s.read_text() for s in sources)
        releases = {inout: (negated, released) for inout, negated, released in
                    re.findall(r"// sim: release (\w+) while (!?)(\w+)", text)}
        unreleased = [p.plain for p in ports if p.mode == "inout" and p.plain not in releases]
        if unreleased:
            return [f"{name}: no '// sim: release' line for inout {', '.join(unreleased)}"]
        ignored = set(re.findall(r"// sim: ignore (\w+)", text))
        shown = [p for p in ports if p.mode != "in" and p.plain not in ignored]
        cycles = stimulus(ports, seed=sum(name.encode()))
        (tmp / "tb.v").write_text(verilog_bench(name, ports, cycles, releases, shown))
        (tmp / "tb.vhd").write_text(vhdl_bench(name, ports, cycles, releases, shown))
        gold = simulate.run_verilog(tmp, [*(s.name for s in sources), "tb.v"])
        vhdl = [str(f.relative_to(tmp)) for f in files] + ["tb.vhd"]
        difference = simulate.first_difference(gold, simulate.run_vhdl(tmp, vhdl, "tb"))
        if difference:
            return [f"{name}: {difference}"]
        good = top_file.read_text()
        mutated = good.replace(bug[0], bug[1], 1)
        if mutated == good:
            return [f"{name}: planted-bug check found nothing to mutate ({bug[0]!r})"]
        top_file.write_text(mutated)
        if not simulate.first_difference(gold, simulate.run_vhdl(tmp, vhdl, "tb")):
            return [f"{name}: planted bug was NOT caught"]
    return []


def cases() -> list[tuple[str, list[Path], list[str], list[Path], Path]]:
    here = Path(__file__).resolve().parent
    found = []
    for source in sorted((here / "cases").glob("*.v")):
        data = sorted((here / "cases").glob(f"{source.stem}.hex"))
        found.append((source.stem, [source], [], data, source.with_suffix(".bug")))
    for case in sorted((here.parent / "equiv" / "cases_v").iterdir()):
        if not case.is_dir():
            continue
        options = case / "options"
        extra = options.read_text().split() if options.exists() else []
        data = [p for p in case.iterdir() if p.suffix in (".hex", ".bin")]
        found.append((case.name, sorted(case.glob("design*.v")), extra, data, case / "bug.txt"))
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("cases", nargs="*", help="only these cases")
    args = parser.parse_args()
    binary = args.binary.resolve()
    for tool in ("iverilog", "vvp", "ghdl"):
        if not shutil.which(tool):
            print(f"run_sim.py: {tool} is not on PATH", file=sys.stderr)
            return 2
    errors: list[str] = []
    selected = [c for c in cases() if not args.cases or c[0] in args.cases]
    for name, sources, extra, data, bug in selected:
        print(f"-- {name} --", flush=True)
        try:
            errors.extend(run_case(binary, name, sources, extra, data,
                                   bug.read_text().splitlines()))
        except RuntimeError as problem:
            errors.append(f"{name}: {problem}")
    if errors:
        for error in errors:
            print(error, file=sys.stderr)
        print(f"{len(errors)} of {len(selected)} case(s) failed", file=sys.stderr)
        return 1
    print(f"{len(selected)} case(s) simulate alike in Icarus and GHDL, each planted bug caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
