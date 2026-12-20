#!/usr/bin/env python3
# run_sim_vhdl.py - VHDL and its converted Verilog, simulated side by side on the same stimulus.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_sim_vhdl.py <hdlbridge> [case ...]   (needs `ghdl`, `yosys`, `iverilog` and `vvp`)
The mirror of run_sim.py, over the VHDL equivalence cases. A case's `starts_unknown` file names
outputs that Verilog may show as x until they are first set. A test, no proof."""

from __future__ import annotations

import argparse
import random
import re
import shutil
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "equiv"))
import run_equiv  # noqa: E402
import simulate  # noqa: E402

CYCLES = 300
GHDL = ["--std=08", "-frelaxed"]
CASES = Path(__file__).resolve().parent.parent / "equiv" / "cases"

# GHDL's flat port list, as (name, direction, width). A record port is one entry a field.
Port = tuple[str, str, int]


def source_text(sources: list[Path]) -> str:
    return "\n".join(re.sub(r"--.*", "", s.read_text()) for s in sources).lower()


def clause(entity: str, keyword: str) -> list[str]:
    """The declarations of the entity's 'generic (..)' or 'port (..)'."""
    start = re.search(rf"\b{keyword}\s*\(", entity)
    if not start:
        return []
    depth, items, last = 1, [], start.end()
    for at in range(start.end(), len(entity)):
        depth += {"(": 1, ")": -1}.get(entity[at], 0)
        if depth == 0 or (depth == 1 and entity[at] == ";"):
            items.append(entity[last:at].strip())
            last = at + 1
        if depth == 0:
            break
    return [item for item in items if item]


def declarations(text: str, top: str) -> tuple[list[str], dict[str, str]]:
    """The bench's constants for the generics, and each port's subtype."""
    entity = re.search(rf"\bentity\s+{top}\s+is\b(.*?)\bend\b", text, re.S)
    if not entity:
        raise RuntimeError(f"no entity {top} in the sources")
    constants = [f"  constant {item.removeprefix('constant ')};"
                 for item in clause(entity[1], "generic")]
    subtypes = {}
    for item in clause(entity[1], "port"):
        names, _, rest = item.partition(":")
        rest = re.sub(r"^\s*(in|out|inout|buffer)\b", "", rest).split(":=")[0].strip()
        for name in names.removeprefix("signal ").split(","):
            subtypes[name.strip()] = rest
    return constants, subtypes


def overloads(text: str) -> list[str]:
    """'put' and 'show' for every type a port can have; array types are read from the sources."""
    lines = []
    for kind, value in (("std_ulogic", "v(v'low)"), ("std_ulogic_vector", "v"),
                        ("unsigned", "unsigned(v)"), ("signed", "signed(v)"),
                        ("integer", "to_integer(unsigned(v))"), ("boolean", "v(v'low) = '1'")):
        lines.append(f"  procedure put(signal t : out {kind}; v : std_logic_vector) is "
                     f"begin t <= {value}; end;")
    for kind in ("std_ulogic", "std_ulogic_vector", "unsigned", "signed"):
        lines.append(f"  function show(x : {kind}; n : natural) return string is "
                     f"begin return to_string(x); end;")
    lines.append("  function show(x : integer; n : natural) return string is begin "
                 "return to_string(std_logic_vector(to_signed(x, n + 1)(n - 1 downto 0))); end;")
    lines.append("  function show(x : boolean; n : natural) return string is begin "
                 "if x then return \"1\"; end if; return \"0\"; end;")
    arrays = re.findall(r"\btype\s+(\w+)\s+is\s+array\s*\([^;]*?\)\s*of\s+(\w+)[^;]*;", text)
    packaged = source_packages(text)
    for name, element in arrays:
        if not any(re.search(rf"\btype\s+{name}\b", body) for body in packaged):
            continue  # an architecture's own type can't be a port's
        convert = element if element in ("signed", "unsigned") else ""
        lines += [
            f"  procedure put(signal t : out {name}; v : std_logic_vector) is",
            "    alias bits : std_logic_vector(v'length - 1 downto 0) is v;",
            "    variable high : integer := v'length - 1;",
            "  begin",
            "    for i in t'range loop",
            f"      t(i) <= {convert}(bits(high downto high - t(i)'length + 1));",
            "      high := high - t(i)'length;",
            "    end loop;",
            "  end;",
            f"  function show(x : {name}; n : natural) return string is",
            "    variable text : string(1 to n);",
            "    variable at : natural := 1;",
            "  begin",
            "    for i in x'range loop",
            "      text(at to at + x(i)'length - 1) := to_string(x(i));",
            "      at := at + x(i)'length;",
            "    end loop;",
            "    return text;",
            "  end;",
        ]
    return lines


def source_packages(text: str) -> list[str]:
    return re.findall(r"\bpackage\s+(?!body\b)\w+\s+is\b(.*?)\bend\b\s*(?:package\b[^;]*)?;",
                      text, re.S)


def signal_of(name: str) -> str:
    """The bench's signal, or field of one, for a port of GHDL's list."""
    base, *fields = re.split(r"[\[\]]+", name.rstrip("]"))
    return ".".join([f"s_{base.lower()}", *fields])


def vhdl_bench(top: str, text: str, ports: list[Port], clocks: list[str],
               cycles: list[dict[str, str]]) -> str:
    constants, subtypes = declarations(text, top)
    uses = sorted(set(re.findall(r"\buse\s+work\.(\w+)", text)))
    # Not 'std.textio.all': it has a 'width' of its own, which would hide a design's.
    lines = ["library ieee;", "use ieee.std_logic_1164.all;", "use ieee.numeric_std.all;",
             *(f"use std.textio.{name};" for name in ("line", "write", "writeline", "output")),
             *(f"use work.{package}.all;" for package in uses),
             "entity hb_tb is end entity;", "architecture bench of hb_tb is", *constants]
    for name, subtype in subtypes.items():
        start = " := '0'" if name in clocks else ""
        lines.append(f"  signal s_{name} : {subtype}{start};")
    lines += overloads(text)
    lines.append("begin")
    hooked = ", ".join(f"{name} => s_{name}" for name in subtypes)
    lines += [f"  dut : entity work.{top} port map ({hooked});", "  process is",
              "    variable row : line;", "    procedure sample is", "    begin",
              "      write(row, string'(\"@\"));"]
    for number, (name, direction, width) in enumerate(p for p in ports if p[1] != "input"):
        if number:
            lines.append("      write(row, string'(\" \"));")
        lines.append(f"      write(row, show({signal_of(name)}, {width}));")
    lines += ["      writeline(output, row);", "    end procedure;", "  begin"]
    for values in cycles:
        lines += [f"    put({signal_of(name)}, \"{bits}\");" for name, bits in values.items()]
        lines.append("    wait for 5 ns; sample;")
        if clocks:
            high = " ".join(f"s_{clock} <= '1';" for clock in clocks)
            low = " ".join(f"s_{clock} <= '0';" for clock in clocks)
            lines.append(f"    {high} wait for 5 ns; sample; {low}")
    lines += ["    wait;", "  end process;", "end architecture;", ""]
    return "\n".join(lines)


def verilog_bench(top: str, ports: list[Port], clocks: list[str],
                  cycles: list[dict[str, str]]) -> str:
    lines = ["module hb_tb;"]
    for name, direction, width in ports:
        kind = "reg" if direction == "input" else "wire"
        # Declared with its value, a clock makes no edge at time zero.
        start = " = 0" if name.lower() in clocks else ""
        lines.append(f"  {kind} [{width - 1}:0] \\{name} {start};")
    hooked = ", ".join(f".\\{name} (\\{name} )" for name, _, _ in ports)
    lines.append(f"  {top} dut({hooked});")
    outputs = [f"\\{name} " for name, direction, _ in ports if direction != "input"]
    show = f'$display("@{" ".join(["%b"] * len(outputs))}", {", ".join(outputs)});'
    ticking = [name for name, _, _ in ports if name.lower() in clocks]
    lines.append("  initial begin")
    for values in cycles:
        lines += [f"    \\{name} = {len(bits)}'b{bits};" for name, bits in values.items()]
        lines.append(f"    #5; {show}")
        if ticking:
            high = " ".join(f"\\{clock} = 1;" for clock in ticking)
            low = " ".join(f"\\{clock} = 0;" for clock in ticking)
            lines.append(f"    {high} #5; {show} {low}")
    lines += ["    $finish;", "  end", "endmodule", ""]
    return "\n".join(lines)


def stimulus(ports: list[Port], clocks: list[str], seed: int) -> list[dict[str, str]]:
    generator = random.Random(seed)
    cycles = []
    for _ in range(CYCLES):
        values = {}
        for name, direction, width in ports:
            if direction != "input" or name.lower() in clocks:
                continue
            # Small values and all-ones too, so that comparisons and carries are exercised.
            choice = generator.randrange(8)
            value = (generator.randrange(3) if choice == 0 else
                     (1 << width) - 1 if choice == 1 else generator.getrandbits(width))
            values[name] = format(value % (1 << width), f"0{width}b")
        cycles.append(values)
    return cycles


def run_vhdl(workdir: Path, sources: list[str]) -> list[str]:
    """What GHDL prints, with its unknowns as Verilog's 'x': any value is right for those."""
    simulate.run(["ghdl", "-i", *GHDL, *sources], workdir)
    simulate.run(["ghdl", "-m", *GHDL, "hb_tb"], workdir)
    # A design's own assertions are for its own testbench: they mustn't end this one.
    out = simulate.run(["ghdl", "-r", *GHDL, "hb_tb", "--ieee-asserts=disable",
                        "--assert-level=none"], workdir)
    unknown = str.maketrans("UXWu-HhLl", "xxxxx1100")
    return [line.translate(unknown) if line.startswith("@") else line for line in out.split("\n")]


def run_verilog(workdir: Path, sources: list[str]) -> list[str]:
    simulate.run(["iverilog", "-g2005", "-o", "tb.vvp", *sources], workdir)
    return simulate.run(["vvp", "-n", "tb.vvp"], workdir).split("\n")


def allow_unset(source: list[str], verilog: list[str], outputs: list[str],
                case: Path) -> list[str]:
    """The source's samples, with any value allowed for a `starts_unknown` output until Verilog
    first gives it one. VHDL starts an enumeration at its first value; the output doesn't."""
    marker = case / "starts_unknown"
    waiting = set(marker.read_text().lower().split()) if marker.exists() else set()
    columns = [at for at, name in enumerate(outputs) if name.lower() in waiting]
    if len(columns) != len(waiting):
        raise RuntimeError(f"{marker}: names an output the design doesn't have")
    allowed = []
    theirs = [line for line in verilog if line.startswith("@")]
    for ours, their in zip((line for line in source if line.startswith("@")), theirs):
        fields, found = ours[1:].split(" "), their[1:].split(" ")
        for at in list(columns):
            if "x" in found[at].lower():
                fields[at] = "x" * len(fields[at])
            else:
                columns.remove(at)
        allowed.append("@" + " ".join(fields))
    return allowed


def convert(binary: Path, case: Path, tmp: Path) -> tuple[list[Path], list[Port]]:
    """The case's Verilog, wrapped where its ports are split so that both benches see GHDL's."""
    top = case.name
    for source in [*case.glob("design*.vhd"), case / "gold.vhd"]:
        shutil.copy(source, tmp / source.name)
    options = case / "verilog_opts.txt"
    extra = [word for line in (options.read_text().split() if options.exists() else [])
             for word in ("--opt", line)]
    outputs = run_equiv.convert(binary, sorted(tmp.glob("design*.vhd")), tmp, extra)
    ports = run_equiv.port_list(
        tmp, f"plugin -i ghdl; ghdl {' '.join(GHDL)} --latches gold.vhd -e {top}; prep -top {top}",
        top)
    split = "array-port=split" in extra
    if split or "record=flatten" in extra:
        run_equiv.write_wrapper(tmp, top, " ".join(o.name for o in outputs), split)
        renamed = tmp / f"{top}.v"
        renamed.write_text(re.sub(rf"^module {top}\b", f"module {top}_flat",
                                  renamed.read_text(), flags=re.M))
        outputs.append(tmp / "wrap.v")
    return outputs, ports


def run_case(binary: Path, case: Path) -> str:
    """"" when the two simulate alike and the planted bug shows."""
    top = case.name
    with tempfile.TemporaryDirectory(prefix=f"hb_simv_{top}_") as tmp_str:
        tmp = Path(tmp_str)
        outputs, ports = convert(binary, case, tmp)
        if any(direction == "inout" for _, direction, _ in ports):
            return f"{top}: has an inout port, which this bench doesn't drive"
        sources = [tmp / "gold.vhd"]  # 'design.vhd' with what GHDL needs, such as the libraries
        text = source_text(sources)
        edges = re.findall(r"(?:rising_edge|falling_edge)\s*\(\s*(\w+)|(\w+)'event", text)
        inputs = [name.lower() for name, direction, _ in ports if direction == "input"]
        named = {name for pair in edges for name in pair}
        clocks = [name for name in inputs if name in named or re.match(r"cl(oc)?k", name)]
        cycles = stimulus(ports, clocks, seed=sum(top.encode()))
        (tmp / "tb.vhd").write_text(vhdl_bench(top, text, ports, clocks, cycles))
        (tmp / "tb.v").write_text(verilog_bench(top, ports, clocks, cycles))
        source = run_vhdl(tmp, [*(s.name for s in sources), "tb.vhd"])
        verilog = [*(o.name for o in outputs), "tb.v"]
        shown = [name for name, direction, _ in ports if direction != "input"]

        def differs() -> str:
            printed = run_verilog(tmp, verilog)
            return simulate.first_difference(allow_unset(source, printed, shown, case), printed)

        difference = differs()
        if difference:
            return f"{top}: {difference.replace('Verilog', 'source ').replace('VHDL   ', 'Verilog')}"
        target = tmp / f"{top}.v"
        find, replace = run_equiv.load_bug_mutation(case)
        good = target.read_text()
        if find not in good:
            return f"{top}: planted-bug check found nothing to mutate ({find!r})"
        target.write_text(good.replace(find, replace, 1))
        if not differs():
            return f"{top}: planted bug was NOT caught"
    return ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("cases", nargs="*", help="only these cases")
    parser.add_argument("--cases-dir", type=Path, default=CASES)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    binary = args.binary.resolve()
    for tool in ("ghdl", "yosys", "iverilog", "vvp"):
        if not shutil.which(tool):
            print(f"run_sim_vhdl.py: {tool} is not on PATH", file=sys.stderr)
            return 2
    run_equiv.TARGET = "verilog"
    selected = [c for c in sorted(args.cases_dir.iterdir())
                if c.is_dir() and (not args.cases or c.name in args.cases)]

    def checked(case: Path) -> str:
        try:
            return run_case(binary, case)
        except (RuntimeError, OSError) as problem:
            return f"{case.name}: {problem}"

    with ThreadPoolExecutor(args.jobs) as pool:
        errors = [error for error in pool.map(checked, selected) if error]
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        print(f"{len(errors)} of {len(selected)} case(s) failed", file=sys.stderr)
        return 1
    print(f"{len(selected)} case(s) simulate alike in GHDL and Icarus, each planted bug caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
