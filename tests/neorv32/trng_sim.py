# trng_sim.py - simulates NEORV32's random generator from the VHDL (GHDL) and from the converted
# SystemVerilog (Verilator) with the same bus traffic. SPDX-License-Identifier: Apache-2.0
"""GHDL cannot synthesize the generator's latch oscillator, so it has no formal comparison. With
'is_simulation_c' true it is deterministic, and can be compared cycle by cycle. A match is
evidence over the cycles run, not a proof."""

from __future__ import annotations

import random
import re
import subprocess
from pathlib import Path

MODULES = ("trng", "neoTRNG", "neoTRNG_cell")
CYCLES = 20000
GENERICS = {"TRNG_FIFO": 4, "NUM_RO": 3, "NUM_INV": 5, "NUM_RBIT": 8}

VHDL_BENCH = """library ieee;
use ieee.std_logic_1164.all;
use std.textio.all;
library neorv32;
use neorv32.neorv32_package.all;

entity tb is end entity;

architecture sim of tb is
  signal clk  : std_ulogic := '0';
  signal rstn : std_ulogic := '0';
  signal req  : bus_req_t := req_terminate_c;
  signal rsp  : bus_rsp_t;
  signal irq  : std_ulogic;
begin
  dut: entity neorv32.neorv32_trng
    generic map ({generics})
    port map (clk_i => clk, rstn_i => rstn, bus_req_i => req, bus_rsp_o => rsp, irq_o => irq);

  process
    file stimulus : text open read_mode is "stimulus.txt";
    file result : text open write_mode is "vhdl.txt";
    variable l, o : line;
    variable v : std_ulogic_vector(35 downto 0);
  begin
    while not endfile(stimulus) loop
      readline(stimulus, l);
      read(l, v);
      rstn <= v(35);
      req.stb <= v(34);
      req.rw <= v(33);
      req.addr <= (others => '0');
      req.addr(2) <= v(32);
      req.data <= v(31 downto 0);
      wait for 5 ns;
      write(o, rsp.ack); write(o, ' '); write(o, rsp.data); write(o, ' '); write(o, irq);
      writeline(result, o);
      clk <= '1';
      wait for 5 ns;
      clk <= '0';
    end loop;
    wait;
  end process;
end architecture;
"""

SV_BENCH = """module tb;
  import neorv32_package::*;
  logic clk = 0, rstn = 0, irq;
  bus_req_t req;
  bus_rsp_t rsp;

  neorv32_trng #({generics}) dut (
    .clk_i(clk), .rstn_i(rstn), .bus_req_i(req), .bus_rsp_o(rsp), .irq_o(irq));

  initial begin
    int stimulus, result;
    logic [35:0] v;
    req = '0;
    stimulus = $fopen("stimulus.txt", "r");
    result = $fopen("sv.txt", "w");
    while ($fscanf(stimulus, "%b", v) == 1) begin
      rstn = v[35];
      req.stb = v[34];
      req.rw = v[33];
      req.addr = '0;
      req.addr[2] = v[32];
      req.data = v[31:0];
      #5;
      $fdisplay(result, "%b %b %b", rsp.ack, rsp.data, irq);
      clk = 1;
      #5;
      clk = 0;
    end
    $finish;
  end
endmodule
"""


def stimulus() -> str:
    """Bus traffic that mostly leaves the generator enabled, reading its data often in the first
    half and rarely in the second, so that the FIFO both drains and fills."""
    rng = random.Random(1)
    lines = []
    for cycle in range(CYCLES):
        data = rng.getrandbits(30) << 2
        data |= (rng.random() < 0.02) << 1 | (rng.random() < 0.97)
        busy = 0.6 if cycle < CYCLES // 2 else 0.01
        bits = (int(cycle >= 20), int(rng.random() < busy), int(rng.random() < 0.3),
                int(rng.random() < 0.7))
        lines.append("".join(map(str, bits)) + f"{data:032b}")
    return "\n".join(lines) + "\n"


def run(command: list, work: Path) -> None:
    result = subprocess.run([str(c) for c in command], cwd=work, capture_output=True, text=True,
                            timeout=900, check=False)
    if result.returncode != 0:
        raise RuntimeError((result.stdout + result.stderr)[-300:])


def simulate_sv(work: Path, sv: list[Path]) -> list[str]:
    run(["verilator", "--binary", "--timing", "-Wno-fatal", "--top-module", "tb",
         "--Mdir", "obj", *sv, "tb.sv"], work)
    run([work / "obj" / "Vtb"], work)
    return (work / "sv.txt").read_text().split("\n")


def differences(vhdl: list[str], sv: list[str]) -> tuple[int, int, int]:
    """Cycles that differ, bits compared and bits the VHDL leaves undefined (and so skipped)."""
    differing = compared = undefined = 0
    for expected, got in zip(vhdl, sv):
        known = [(e, g) for e, g in zip(expected, got) if e in "01"]
        undefined += sum(1 for e in expected if e not in "01 ")
        compared += len(known)
        differing += any(e != g for e, g in known)
    return differing + abs(len(vhdl) - len(sv)), compared, undefined


def compare(binary: Path, checkout: Path, work: Path) -> tuple[str, str]:
    core = checkout / "rtl" / "core"
    package = (core / "neorv32_package.vhd").read_text()
    # Without its pragmas 'is_simulation_c' is true for both the simulator and the converter.
    package = re.sub(r"(?mi)^\s*--\s*(pragma translate_o\w+|RTL_SYNTHESIS \w+)\s*$", "", package)
    (work / "neorv32_package.vhd").write_text(package)
    sources = [work / "neorv32_package.vhd", core / "neorv32_prim.vhd", core / "neorv32_trng.vhd"]

    generics = ", ".join(f"{k} => {v}" for k, v in GENERICS.items())
    parameters = ", ".join(f".{k}({v})" for k, v in GENERICS.items())
    (work / "tb.vhd").write_text(VHDL_BENCH.replace("{generics}", generics))
    (work / "tb.sv").write_text(SV_BENCH.replace("{generics}", parameters))
    (work / "stimulus.txt").write_text(stimulus())
    try:
        flags = ["--std=08", "--work=neorv32"]
        run(["ghdl", "-a", *flags, *sources, "tb.vhd"], work)
        run(["ghdl", "-e", *flags, "tb"], work)
        run(["ghdl", "-r", *flags, "tb"], work)
        run([binary, "--to", "sv", *sources, "-o", work / "sv"], work)
        package_sv = work / "sv" / "neorv32_package.sv"
        sv = [package_sv] + sorted(f for f in (work / "sv").glob("*.sv") if f != package_sv)
        vhdl = (work / "vhdl.txt").read_text().split("\n")
        differing, compared, undefined = differences(vhdl, simulate_sv(work, sv))
        if differing:
            return "DIFFERS", f"{differing} of {CYCLES} simulated cycles, see {work}"
        # The comparison has to be able to fail: invert the oscillator's output.
        cell = work / "sv" / "neoTRNG_cell.sv"
        text, count = re.subn(r"assign rnd_o = ", "assign rnd_o = ~", cell.read_text(), count=1)
        cell.write_text(text)
        if not count or not differences(vhdl, simulate_sv(work, sv))[0]:
            return "NOTRUN", "a planted fault went unnoticed by the simulation"
    except (RuntimeError, subprocess.TimeoutExpired, FileNotFoundError) as error:
        return "NOTRUN", f"simulation: {error}"[:300]
    return "SIMULATED", (f"{CYCLES} cycles match ({compared} bits; {undefined} undefined in the "
                         "VHDL skipped); not a proof")
