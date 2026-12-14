# wrapper_sim.py - runs a wrapper or test setup from the VHDL (GHDL) and from the converted
# SystemVerilog (Verilator), comparing every output. SPDX-License-Identifier: Apache-2.0
"""For the tops the formal tools can't finish. Both sides get the same clock, reset, serial text
and pseudo-random levels on every other input. A match is evidence over that run, not a proof."""

from __future__ import annotations

import random
import re
import subprocess
from pathlib import Path

import soc_sim
from soc_sim import CYCLES, RESET, compare_traces, run, without_simulation_code

CLOCK = 1_000_000  # Hz, for a top with a CLOCK_FREQUENCY generic: keeps the serial bit short
# The image in 'approm' blinks every half second of its own clock: told a slow one, it moves.
SLOW = {"neorv32_test_setup_approm": 1000}
# Never-written memories start as zeros in the VHDL too, as in the two-state simulation of the
# output: comparing 'U' gives a definite '0' where 0 may not, and random code would diverge.
MEMORIES = {"neorv32_cpu_regfile.vhd": "signal regfile : regfile_t",
            "neorv32_prim.vhd": r"signal (?:fifo|spram) : ram_t"}


def ports_of(source: Path, top: str) -> list[tuple[str, str, str]]:
    """The entity's ports as (name, direction, subtype)."""
    text = source.read_text()
    entity = text[re.search(rf"(?im)^entity {top}\b", text).start():]
    clause = re.sub(r"--[^\n]*", "", entity[entity.index("port ("):])
    clause = clause[:re.search(r"(?i)\bend\b", clause).start()]
    return re.findall(r"(\w+)\s*:\s*(in|out)\s+(\w+(?:\s*\([^()]*\))?)", clause)


def width(subtype: str) -> int:
    bounds = re.search(r"\((\d+)\s+downto\s+(\d+)\)", subtype)
    return int(bounds[1]) - int(bounds[2]) + 1 if bounds else 1


def vhdl_bench(top: str, params: dict, ports: list, driven: list) -> str:
    signals = [f"  signal {n} : {t}{' := ' + repr('0') if d == 'in' and width(t) == 1 else ''};"
               for n, d, t in ports]
    generics = ", ".join(f"{k} => {str(v).lower() if isinstance(v, bool) else v}"
                         for k, v in params.items())
    total = sum(width(t) for _, t in driven)
    assigns, high = [], total
    for name, subtype in driven:
        high -= width(subtype)
        span = f"{high + width(subtype) - 1} downto {high}" if width(subtype) > 1 else f"{high}"
        assigns.append(f"      {name} <= v({span});")
    writes = [f"      write(o, {n}); write(o, ' ');" for n, d, _ in ports if d == "out"]
    return "\n".join([
        "library ieee;", "use ieee.std_logic_1164.all;", "use std.textio.all;",
        "library neorv32;", "", "entity tb is end entity;", "", "architecture sim of tb is",
        *signals, "begin", f"  dut: entity neorv32.{top}",
        *([f"    generic map ({generics})"] if generics else []),
        "    port map (" + ", ".join(f"{n} => {n}" for n, _, _ in ports) + ");", "",
        "  process",
        '    file stimulus : text open read_mode is "stimulus.txt";',
        '    file result : text open write_mode is "vhdl.txt";',
        "    variable l, o : line;", f"    variable v : std_ulogic_vector({total - 1} downto 0);",
        "  begin", "    clk_i <= '0';", "    while not endfile(stimulus) loop",
        "      readline(stimulus, l);", "      read(l, v);", *assigns, "      wait for 5 ns;",
        *writes, "      writeline(result, o);", "      clk_i <= '1';", "      wait for 5 ns;",
        "      clk_i <= '0';", "    end loop;", "    wait;", "  end process;",
        "end architecture;", ""])


def sv_bench(top: str, params: dict, ports: list, driven: list) -> str:
    decls = [f"  logic [{width(t) - 1}:0] {n}{' = 0' if d == 'in' else ''};" for n, d, t in ports]
    overrides = ", ".join(f".{k}({int(v)})" for k, v in params.items())
    total = sum(width(t) for _, t in driven)
    outputs = [n for n, d, _ in ports if d == "out"]
    return "\n".join([
        "module tb;", *decls,
        f"  {top} " + (f"#({overrides}) " if overrides else "") + "dut ("
        + ", ".join(f".{n}({n})" for n, _, _ in ports) + ");",
        "  initial begin", "    int stimulus, result;", f"    logic [{total - 1}:0] v;",
        '    stimulus = $fopen("stimulus.txt", "r");', '    result = $fopen("sv.txt", "w");',
        "    clk_i = 0;", '    while ($fscanf(stimulus, "%b", v) == 1) begin',
        "      {" + ", ".join(n for n, _ in driven) + "} = v;", "      #5;",
        f'      $fdisplay(result, "{"%b " * len(outputs)}", {", ".join(outputs)});',
        "      clk_i = 1;", "      #5;", "      clk_i = 0;", "    end", "    $finish;", "  end",
        "endmodule", ""])


def instruction(levels: random.Random) -> int:
    """A random RV32I word that can't trap, or a CPU fed from the bus loops at its trap vector.
    Accesses are bytes off x31, which points at uncached memory, so stores show on the bus."""
    rd, rs1, rs2 = levels.randrange(1, 31), levels.randrange(32), levels.randrange(32)
    kind = levels.choice(["op", "imm", "lui", "base", "store", "load", "branch"])
    if kind == "op":
        return rs2 << 20 | rs1 << 15 | levels.randrange(8) << 12 | rd << 7 | 0x33
    if kind == "imm":
        funct3 = levels.choice([0, 2, 3, 4, 6, 7])
        return levels.getrandbits(12) << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | 0x13
    if kind == "lui":
        return levels.getrandbits(20) << 12 | rd << 7 | 0x37
    if kind == "base":
        return 0xF0000 << 12 | 31 << 7 | 0x37
    offset = levels.randrange(512)
    if kind == "store":
        return (offset >> 5) << 25 | rs2 << 20 | 31 << 15 | (offset & 31) << 7 | 0x23
    if kind == "load":
        return offset << 20 | 31 << 15 | levels.choice([0, 4]) << 12 | rd << 7 | 0x03
    funct3, forward = levels.choice([0, 1, 4, 5, 6, 7]), 4 * levels.randrange(1, 8)
    return rs2 << 20 | rs1 << 15 | funct3 << 12 | forward << 7 | 0x63


def stimulus(driven: list) -> str:
    """One line per cycle: every driven input, first port leftmost."""
    levels = random.Random(1)
    serial = soc_sim.stimulus().split()  # reset in the first column, typed text in the second
    held = {name: (0, "") for name, _ in driven}
    lines = []
    for cycle in range(CYCLES):
        line = ""
        for name, subtype in driven:
            if name == "rstn_i":
                line += serial[cycle][0]
            elif "rxd" in name:
                line += serial[cycle][1]
            elif name.endswith(("ack_i", "err_i")):
                # One-cycle pulses, as a bus slave gives; a held or constant error hangs the CPU.
                line += str(int(levels.randrange(8 if name.endswith("ack_i") else 512) == 0))
            else:
                left, value = held[name]
                if not left:
                    left = levels.randint(1, 16)
                    number = levels.getrandbits(width(subtype))
                    if name.endswith("dat_i") and width(subtype) == 32:
                        number = instruction(levels)
                    value = f"{number:0{width(subtype)}b}"
                held[name] = (left - 1, value)
                line += value
        lines.append(line)
    return "\n".join(lines) + "\n"


def simulate_sv(work: Path, sv: list[Path], tops: str) -> None:
    run(["rm", "-rf", "obj"], work)
    run(["verilator", "--binary", "--timing", "-Wno-fatal", "--x-assign", "0", "--x-initial", "0",
         "-j", "4", "--top-module", "tb", "--Mdir", "obj", *sv, tops], work)
    run([work / "obj" / "Vtb"], work)


def activity(work: Path, outputs: list[str]) -> tuple[int, str]:
    """How often an output changed, and the serial port's output if there is one."""
    changes, previous, wire = 0, None, []
    with open(work / "vhdl.txt") as vhdl:
        for cycle, line in enumerate(vhdl):
            fields = line.split()
            changes += cycle > RESET.stop and fields != previous
            previous = fields
            if "uart0_txd_o" in outputs:
                wire.append(fields[outputs.index("uart0_txd_o")])
    return changes, soc_sim.serial_text(wire)


def compare(binary: Path, checkout: Path, work: Path, files: list[str], top: str,
            params: dict) -> tuple[str, str]:
    rtl = checkout / "rtl"
    originals = [Path(line.replace("$NEORV32_HOME", str(checkout)))
                 for line in (rtl / "file_list_core.f").read_text().split()]
    originals += [rtl / name for name in files]
    try:
        (work / "vhd").mkdir(exist_ok=True)
        # A clock hard-coded in the top is lowered, in a copy both sides read, or a character at
        # the bootloader's baud rate would take longer than half the run.
        slower, count = re.subn(r"(CLOCK_FREQUENCY\s*=>\s*)[1-9][\d_]*", rf"\g<1>{CLOCK}",
                                originals[-1].read_text())
        if count:
            originals[-1] = work / originals[-1].name
            originals[-1].write_text(slower)
        sources = []
        for original in originals:
            copy = work / "vhd" / original.name
            text = without_simulation_code(original.read_text())
            if original.name in MEMORIES:
                text, count = re.subn(rf"({MEMORIES[original.name]});",
                                      r"\1 := (others => (others => '0'));", text)
                if not count:
                    return "NOTRUN", f"no memory to initialise in {original.name}"
            copy.write_text(text)
            sources.append(copy)
        run([binary, "--to", "sv", *originals, "-o", work / "sv"], work)
        package = work / "sv" / "neorv32_package.sv"
        sv = [package] + sorted(f for f in (work / "sv").glob("*.sv") if f != package)

        ports = ports_of(originals[-1], top)
        # Memories are shrunk only to keep a proof small; the built-in program needs the real ones.
        params = {k: v for k, v in params.items() if k not in ("IMEM_SIZE", "DMEM_SIZE")}
        if re.search(r"\bCLOCK_FREQUENCY\b", originals[-1].read_text().split("port (")[0]):
            params = {**params, "CLOCK_FREQUENCY": SLOW.get(top, CLOCK)}
        driven = [(n, t) for n, d, t in ports if d == "in" and n != "clk_i"]
        outputs = [n for n, d, _ in ports if d == "out"]
        (work / "tb.vhd").write_text(vhdl_bench(top, params, ports, driven))
        (work / "tb.sv").write_text(sv_bench(top, params, ports, driven))
        (work / "stimulus.txt").write_text(stimulus(driven))

        flags = ["--std=08", "--work=neorv32", "-frelaxed"]
        run(["ghdl", "-a", *flags, *sources, "tb.vhd"], work)
        run(["ghdl", "-e", *flags, "tb"], work)
        run(["ghdl", "-r", *flags, "tb", "--ieee-asserts=disable"], work)
        simulate_sv(work, sv, "tb.sv")
        difference, compared, undefined = compare_traces(work, outputs)
        if difference:
            return "DIFFERS", f"{difference}; see {work}"
        changes, printed = activity(work, outputs)
        if changes < 100:
            return "NOTRUN", f"the outputs hardly moved ({changes} changes), so nothing was tested"

        # The comparison has to be able to fail: corrupt what is written to the registers.
        regfile = work / "sv" / "neorv32_cpu_regfile.sv"
        text, count = re.subn(r"(regfile\[addr\[[^\]]*\]\] <= )rd_data_i;", r"\1~rd_data_i;",
                              regfile.read_text(), count=1)
        regfile.write_text(text)
        simulate_sv(work, sv, "tb.sv")
        if not count or compare_traces(work, outputs)[0] is None:
            return "NOTRUN", "a planted fault went unnoticed by the simulation"
    except (RuntimeError, subprocess.TimeoutExpired, FileNotFoundError) as error:
        return "NOTRUN", f"simulation: {error}"[:600]
    return "SIMULATED", (f"{CYCLES} cycles match: outputs changed in {changes} of them, "
                         f"{len(printed)} characters printed, {compared} bits compared, "
                         f"{undefined} undefined in the VHDL skipped; not a proof")
