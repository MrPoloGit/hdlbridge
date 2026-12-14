# soc_sim.py - boots NEORV32's bootloader on the whole SoC, from the VHDL (GHDL) and from the
# converted SystemVerilog (Verilator), comparing every output. SPDX-License-Identifier: Apache-2.0
"""The fully featured SoC is too large for the formal tools. Here both sides get the same clock,
reset and serial input, with every option on (bar the random generator, whose oscillator can't be
simulated) and the CPUs' trace ports compared. A match is evidence over what the bootloader
exercises, not a proof."""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

import svtext
from generics import TOP_SIZES

CYCLES = 100_000
CLOCK = 1_000_000  # Hz, as the SoC is told: keeps the serial port's bit short
BAUD = 19_200  # the bootloader's
TYPED = "h\ri\r"  # help, then system information
RESET = range(2, 20)  # low here; before it, state is undefined by design and isn't compared
# Booleans that stay off: each excludes another option, or (the generator) can't be simulated.
LEFT_OFF = {"TRACE_SIMLOG_EN", "OCD_EXT_DTM", "RISCV_ISA_E", "IO_TRNG_EN"}


def without_simulation_code(text: str) -> str:
    """What synthesis sees: 'translate_off' regions removed, as the converter removes them."""
    tools = r"(?:pragma|synthesis|synopsys)\s+"
    off = rf"--\s*(?:{tools}(?:translate|synthesis)_off|RTL_SYNTHESIS\s+OFF)"
    on = rf"--\s*(?:{tools}(?:translate|synthesis)_on|RTL_SYNTHESIS\s+ON)"
    return re.sub(rf"(?ims)^[ \t]*{off}.*?^[ \t]*{on}[^\n]*$", "", text)


def vhdl_ports(core: Path) -> list[tuple[str, str, str, str]]:
    """neorv32_top's ports as (name, direction, subtype, idle value)."""
    text = (core / "neorv32_top.vhd").read_text()
    entity = text[re.search(r"(?m)^entity neorv32_top\b", text).start():]
    clause = re.sub(r"--[^\n]*", "", entity[entity.index("port ("):entity.index("end entity")])
    ports = []
    for name, direction, subtype, default in re.findall(
            r"(\w+)\s*:\s*(in|out)\s+([\w]+(?:\([^()]*\))?)\s*(?::=\s*(\([^()]*\)|'\w'))?", clause):
        idle = default.replace("'L'", "'0'").replace("'H'", "'1'")
        ports.append((name, direction, subtype, idle))
    return ports


def record_fields(core: Path, record: str) -> list[str]:
    package = re.sub(r"--[^\n]*", "", (core / "neorv32_package.vhd").read_text())
    body = re.search(rf"(?is)type\s+{record}\s+is\s+record(.*?)end record", package)[1]
    return [name for names in re.findall(r"([\w\s,]+?)\s*:", body)
            for name in re.findall(r"\w+", names)]


def vhdl_bench(core: Path, params: dict) -> tuple[str, list[str]]:
    """The VHDL testbench, and the names of what it writes each cycle."""
    signals, connections, writes, names = [], [], [], []
    for name, direction, subtype, idle in vhdl_ports(core):
        start = f" := {idle}" if idle else (" := '0'" if direction == "in" else "")
        signals.append(f"  signal {name} : {subtype}{start};")
        connections.append(f"{name} => {name}")
        if direction != "out":
            continue
        record = subtype if subtype.endswith("_t") else None
        for part in ([f"{name}.{f}" for f in record_fields(core, record)] if record else [name]):
            writes.append(f"      write(o, {part}); write(o, ' ');")
            names.append(part)
    generics = ",\n      ".join(f"{k} => {str(v).lower() if isinstance(v, bool) else v}"
                                for k, v in params.items())
    bench = "\n".join([
        "library ieee;", "use ieee.std_logic_1164.all;", "use std.textio.all;",
        "library neorv32;", "use neorv32.neorv32_package.all;", "",
        "entity tb is end entity;", "", "architecture sim of tb is", *signals, "begin",
        "  dut: entity neorv32.neorv32_top", f"    generic map (\n      {generics})",
        "    port map (" + ", ".join(connections) + ");", "",
        "  process",
        '    file stimulus : text open read_mode is "stimulus.txt";',
        '    file result : text open write_mode is "vhdl.txt";',
        "    variable l, o : line;", "    variable v : std_ulogic_vector(1 downto 0);",
        "  begin",
        "    clk_i <= '0';", "    while not endfile(stimulus) loop",
        "      readline(stimulus, l);", "      read(l, v);",
        "      rstn_i <= v(1);", "      uart0_rxd_i <= v(0);", "      wait for 5 ns;",
        *writes, "      writeline(result, o);",
        "      clk_i <= '1';", "      wait for 5 ns;", "      clk_i <= '0';",
        "    end loop;", "    wait;", "  end process;", "end architecture;", ""])
    return bench, names


def sv_bench(top: str, params: dict, names: list[str], idle_high: set[str]) -> str:
    header = top[top.index("module neorv32_top"):top.index("\n);")]
    everything = dict(re.findall(r"parameter [^=]*?(\w+) = ([^\n]*?),?\n", header))
    everything.update({k: str(int(v)) for k, v in params.items()})
    decls, connections = [], []
    for direction, decl, name in re.findall(r"(?m)^\s*(input|output)\s+(.*?)\s*(\w+),?$", header):
        start = ""
        if direction == "input":
            idle = "1" if name in idle_high else "0"
            start = f" = '{idle}"
        decls.append(f"  {decl} {name}{start};")
        connections.append(f".{name}({name})")
    widths = [f"  localparam {'logic [31:0] ' if v.startswith('32') else ''}{k} = {v};"
              for k, v in everything.items() if re.search(rf"\b{k}\b", "\n".join(decls))]
    overrides = ", ".join(f".{k}({int(v)})" for k, v in params.items())
    shows = ", ".join(names)
    formats = "%b " * len(names)
    return "\n".join([
        "module tb;", "  import neorv32_package::*;", *widths, *decls,
        f"  neorv32_top #({overrides}) dut (" + ", ".join(connections) + ");",
        "  initial begin", "    int stimulus, result;", "    logic [1:0] v;",
        '    stimulus = $fopen("stimulus.txt", "r");', '    result = $fopen("sv.txt", "w");',
        "    clk_i = 0;", '    while ($fscanf(stimulus, "%b", v) == 1) begin',
        "      rstn_i = v[1];", "      uart0_rxd_i = v[0];", "      #5;",
        f'      $fdisplay(result, "{formats}", {shows});',
        "      clk_i = 1;", "      #5;", "      clk_i = 0;", "    end", "    $finish;", "  end",
        "endmodule", ""])


def stimulus() -> str:
    """Reset and the serial input: idle, then TYPED once the bootloader is waiting."""
    bit = CLOCK / BAUD
    wire = [1] * CYCLES
    for index, char in enumerate(TYPED):
        frame = [0] + [ord(char) >> i & 1 for i in range(8)] + [1]
        start = CYCLES // 2 + int(index * 14 * bit)
        for position, level in enumerate(frame):
            for cycle in range(start + int(position * bit), start + int((position + 1) * bit)):
                wire[cycle] = level
    # Reset is pulsed after the start: the output's asynchronous reset waits for its falling edge.
    return "".join(f"{int(cycle not in RESET)}{wire[cycle]}\n" for cycle in range(CYCLES))


def serial_text(wire: list[str]) -> str:
    """Decodes what the serial port sent."""
    bit = CLOCK / BAUD
    text, at = [], 1
    while at < len(wire) - int(10 * bit):
        if wire[at - 1] == "1" and wire[at] == "0":
            bits = [wire[at + int((i + 1.5) * bit)] for i in range(8)]
            if all(b in "01" for b in bits):
                text.append(chr(int("".join(reversed(bits)), 2)))
            at += int(9.5 * bit)
        at += 1
    return "".join(text)


def run(command: list, work: Path) -> None:
    result = subprocess.run([str(c) for c in command], cwd=work, capture_output=True, text=True,
                            timeout=3600, check=False)
    if result.returncode != 0:
        raise RuntimeError((result.stdout + result.stderr)[-600:])


def simulate_sv(work: Path, sv: list[Path]) -> None:
    shutil.rmtree(work / "obj", ignore_errors=True)
    run(["verilator", "--binary", "--timing", "-Wno-fatal", "--x-assign", "0", "--x-initial", "0",
         "-j", "4", "--top-module", "tb", "--Mdir", "obj", *sv, "tb.sv"], work)
    run([work / "obj" / "Vtb"], work)


def compare_traces(work: Path, names: list[str]) -> tuple[str | None, int, int]:
    """The first difference (if any), bits compared and bits the VHDL leaves undefined."""
    compared = undefined = cycles = 0
    with open(work / "vhdl.txt") as vhdl, open(work / "sv.txt") as sv:
        for cycle, (expected, got) in enumerate(zip(vhdl, sv)):
            cycles += 1
            if cycle < RESET.start:
                continue
            for name, e, g in zip(names, expected.split(), got.split()):
                known = sum(c in "01" for c in e)
                compared += known
                undefined += len(e) - known
                if e != g and (len(e) != len(g) or
                               any(a in "01" and a != b for a, b in zip(e, g))):
                    return f"cycle {cycle}, {name}: VHDL {e}, output {g}", compared, undefined
    if cycles != CYCLES:
        return f"the runs stopped after {cycles} of {CYCLES} cycles", compared, undefined
    return None, compared, undefined


def activity(work: Path, names: list[str]) -> tuple[int, str]:
    """Instructions the first CPU retired, and the serial port's output."""
    valid, txd = names.index("trace_cpu0_o.valid"), names.index("uart0_txd_o")
    retired, wire = 0, []
    with open(work / "vhdl.txt") as vhdl:
        for line in vhdl:
            fields = line.split()
            retired += fields[valid] == "1"
            wire.append(fields[txd])
    return retired, serial_text(wire)


def compare(binary: Path, checkout: Path, work: Path) -> tuple[str, str]:
    rtl = checkout / "rtl"
    core = rtl / "core"
    originals = [Path(line.replace("$NEORV32_HOME", str(checkout)))
                 for line in (rtl / "file_list_core.f").read_text().split()]
    try:
        (work / "vhd").mkdir(exist_ok=True)
        sources = []
        for original in originals:
            copy = work / "vhd" / original.name
            copy.write_text(without_simulation_code(original.read_text()))
            sources.append(copy)
        run([binary, "--to", "sv", *originals, "-o", work / "sv"], work)
        package = work / "sv" / "neorv32_package.sv"
        sv = [package] + sorted(f for f in (work / "sv").glob("*.sv") if f != package)

        top = svtext.read(work / "sv" / "neorv32_top.sv")
        params: dict = {name: True for name in re.findall(r"parameter bit (\w+)", top)
                        if name not in LEFT_OFF}
        params.update(TOP_SIZES)
        params["CLOCK_FREQUENCY"] = CLOCK
        bench, names = vhdl_bench(core, params)
        idle_high = {name for name, _, _, idle in vhdl_ports(core) if idle == "'1'"}
        (work / "tb.vhd").write_text(bench)
        (work / "tb.sv").write_text(sv_bench(top, params, names, idle_high))
        (work / "stimulus.txt").write_text(stimulus())

        flags = ["--std=08", "--work=neorv32", "-frelaxed"]
        run(["ghdl", "-a", *flags, *sources, "tb.vhd"], work)
        run(["ghdl", "-e", *flags, "tb"], work)
        run(["ghdl", "-r", *flags, "tb", "--ieee-asserts=disable"], work)
        simulate_sv(work, sv)
        difference, compared, undefined = compare_traces(work, names)
        if difference:
            return "DIFFERS", f"{difference}; see {work}"
        retired, printed = activity(work, names)
        if retired < 1000 or "NEORV32" not in printed:
            return "NOTRUN", f"the SoC did not boot ({retired} instructions, {printed!r:.80})"

        # The comparison has to be able to fail: corrupt what is written to the registers.
        regfile = work / "sv" / "neorv32_cpu_regfile.sv"
        text, count = re.subn(r"(regfile\[addr\[[^\]]*\]\] <= )rd_data_i;", r"\1~rd_data_i;",
                              regfile.read_text(), count=1)
        regfile.write_text(text)
        simulate_sv(work, sv)
        if not count or compare_traces(work, names)[0] is None:
            return "NOTRUN", "a planted fault went unnoticed by the simulation"
    except (RuntimeError, subprocess.TimeoutExpired, FileNotFoundError) as error:
        return "NOTRUN", f"simulation: {error}"[:600]
    return "SIMULATED", (f"{CYCLES} cycles match: {retired} instructions retired, "
                         f"{len(printed)} characters printed, {compared} bits compared, "
                         f"{undefined} undefined in the VHDL skipped; not a proof")
