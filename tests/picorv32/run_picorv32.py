#!/usr/bin/env python3
# run_picorv32.py - converts PicoRV32, proves its modules and runs a program on both cores.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_picorv32.py <hdlbridge> <picorv32-checkout> [--no-proof] [--to sv]
Proves each module equivalent, then tests by simulation, `parallel_case` overlaps included.
Needs `ghdl`, `yosys`, `eqy`, `iverilog`, `vvp`, `verilator`, and the checkout at COMMIT."""

from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "equiv"))
sys.path.insert(0, str(HERE.parent / "sim"))
import program  # noqa: E402
import run_equiv_v  # noqa: E402
import simulate  # noqa: E402

COMMIT = "ef203c2b0a3fb793280f5114941416c425c5b461"
MODULES = ["picorv32_regs", "picorv32_axi_adapter", "picorv32_pcpi_fast_mul",
           "picorv32_pcpi_div", "picorv32_pcpi_mul", "picorv32", "picorv32_axi", "picorv32_wb"]
CYCLES = 6000
PLANTED = ("else reg_op1 + reg_op2", "else reg_op1 or reg_op2")  # an add that must be noticed
PLANTED_SV = (": (reg_op1 + reg_op2)", ": (reg_op1 | reg_op2)")  # the same in SystemVerilog
MEMORY_WORDS = 256

# With COMPRESSED_ISA=0 both name one mux, which Yosys also uses as the load of mem_rdata_q. Cut
# there, EQY gives them values the core can't produce; unmatched, they stay logic.
UNMATCHED = ("*mem_rdata_latched", "*mem_rdata_latched_noshuffle")
# The SystemVerilog side reads `pcpi_wr` from `active`, the Verilog through its alias
# `pcpi_ready`. Cut apart, EQY compares two free values; one partition keeps the alias's driver.
TOGETHER_SV = {"picorv32_pcpi_fast_mul": "pcpi_*"}
# The proof of the core must refute a wrong load of that register.
PLANTED_PROOF = ("else unsigned(mem_rdata);", "else unsigned(not mem_rdata);")
PLANTED_PROOF_SV = ("mem_rdata_latched : mem_rdata);", "mem_rdata_latched : ~mem_rdata);")
# The attribute, with the 'case' it is on.
PARALLEL_CASE = r"\(\*\s*parallel_case\s*(,\s*full_case\s*)?\*\)(\s*)case\b"
# Two items that match together, for the overlap check to catch.
PLANTED_OVERLAP = ("unique0 case (1'b1)", "unique0 case (1'b1)\n resetn: ;\n resetn: ;")

# Parameters declared '[0:0]' are vectors of one bit in the VHDL, the rest are integers.
ONE_BIT = {"COMPRESSED_ISA", "BARREL_SHIFTER", "ENABLE_MUL", "ENABLE_DIV", "ENABLE_FAST_MUL",
           "TWO_CYCLE_ALU", "TWO_CYCLE_COMPARE", "TWO_STAGE_SHIFT", "ENABLE_REGS_DUALPORT",
           "LATCHED_MEM_RDATA"}
CONFIGURATIONS = {
    "default": {},
    "multiply": {"ENABLE_MUL": 1, "ENABLE_DIV": 1, "BARREL_SHIFTER": 1},
    "fast": {"ENABLE_FAST_MUL": 1, "ENABLE_DIV": 1, "COMPRESSED_ISA": 1},
    "slow": {"TWO_CYCLE_ALU": 1, "TWO_CYCLE_COMPARE": 1, "TWO_STAGE_SHIFT": 0,
             "ENABLE_REGS_DUALPORT": 0},
}


def verilog_bench(words: list[int], parameters: dict[str, int]) -> str:
    load = "\n".join(f"    memory[{i}] = 32'h{w:08x};" for i, w in enumerate(words))
    overrides = ", ".join(f".{n}({v})" for n, v in parameters.items())
    return f"""module tb;
  reg clk = 0;
  reg resetn = 0;
  wire trap, mem_valid, mem_instr;
  reg mem_ready = 0;
  wire [31:0] mem_addr, mem_wdata;
  wire [3:0] mem_wstrb;
  reg [31:0] mem_rdata = 0;
  reg [31:0] memory [0:{MEMORY_WORDS - 1}];
  integer cycle = 0, i;
  picorv32 {f"#({overrides}) " if overrides else ""}dut (.clk(clk), .resetn(resetn), .trap(trap),
      .mem_valid(mem_valid), .mem_instr(mem_instr), .mem_ready(mem_ready), .mem_addr(mem_addr),
      .mem_wdata(mem_wdata), .mem_wstrb(mem_wstrb), .mem_rdata(mem_rdata), .pcpi_wr(1'b0),
      .pcpi_rd(32'b0), .pcpi_wait(1'b0), .pcpi_ready(1'b0), .irq(32'b0));
  always #5 clk = ~clk;
  always @(posedge clk) begin
    cycle <= cycle + 1;
    if (cycle == 8) resetn <= 1;
    mem_ready <= 0;
    if (resetn && mem_valid && !mem_ready) begin
      mem_ready <= 1;
      mem_rdata <= memory[mem_addr[9:2]];
      for (i = 0; i < 4; i = i + 1)
        if (mem_wstrb[i]) memory[mem_addr[9:2]][8*i +: 8] <= mem_wdata[8*i +: 8];
    end
    if (resetn && mem_valid && mem_ready)
      $display("@%h %b %h %b %h %h", cycle, mem_instr, mem_addr, mem_wstrb,
               mem_wstrb ? mem_wdata : 32'h0, mem_wstrb ? 32'h0 : mem_rdata);
    if (trap || cycle == {CYCLES}) begin
      $display("@trap %b at %h", trap, cycle);
      $finish;
    end
  end
  initial begin
    for (i = 0; i < {MEMORY_WORDS}; i = i + 1) memory[i] = 0;
{load}
  end
endmodule
"""


def vhdl_bench(words: list[int], parameters: dict[str, int]) -> str:
    load = ", ".join(f'{i} => x"{w:08X}"' for i, w in enumerate(words))
    overrides = ", ".join(f'{n} => "{v}"' if n in ONE_BIT else f"{n} => {v}"
                          for n, v in parameters.items())
    generics = f"generic map ({overrides}) " if overrides else ""
    zero = "(others => '0')"
    return f"""library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.textio.all;
entity tb is end entity;
architecture bench of tb is
  signal clk : std_logic := '0';
  signal resetn : std_logic := '0';
  signal trap, mem_valid, mem_instr : std_logic;
  signal mem_ready : std_logic := '0';
  signal mem_addr, mem_wdata : std_logic_vector(31 downto 0);
  signal mem_wstrb : std_logic_vector(3 downto 0);
  signal mem_rdata : std_logic_vector(31 downto 0) := {zero};
  signal done : boolean := false;
begin
  dut : entity work.picorv32 {generics}port map (clk => clk, resetn => resetn, trap => trap,
    mem_valid => mem_valid, mem_instr => mem_instr, mem_ready => mem_ready, mem_addr => mem_addr,
    mem_wdata => mem_wdata, mem_wstrb => mem_wstrb, mem_rdata => mem_rdata, pcpi_wr => '0',
    pcpi_rd => {zero}, pcpi_wait => '0', pcpi_ready => '0', irq => {zero});
  clk <= not clk after 5 ns when not done else '0';
  process (clk) is
    type memory_t is array (0 to {MEMORY_WORDS - 1}) of std_logic_vector(31 downto 0);
    variable memory : memory_t := ({load}, others => (others => '0'));
    variable cycle : natural := 0;
    variable row : line;
    variable at : natural;
    variable word : std_logic_vector(31 downto 0);
  begin
    if rising_edge(clk) and not done then
      if cycle = 8 then
        resetn <= '1';
      end if;
      mem_ready <= '0';
      if resetn = '1' and mem_valid = '1' and mem_ready = '0' then
        mem_ready <= '1';
        at := to_integer(unsigned(mem_addr(9 downto 2)));
        word := memory(at);
        mem_rdata <= word;
        for i in 0 to 3 loop
          if mem_wstrb(i) = '1' then
            word(8 * i + 7 downto 8 * i) := mem_wdata(8 * i + 7 downto 8 * i);
          end if;
        end loop;
        memory(at) := word;
      end if;
      if resetn = '1' and mem_valid = '1' and mem_ready = '1' then
        write(row, "@" & to_hstring(to_unsigned(cycle, 32)) & " " & to_string(mem_instr) & " "
              & to_hstring(mem_addr) & " " & to_string(mem_wstrb) & " ");
        if mem_wstrb /= "0000" then
          write(row, to_hstring(mem_wdata) & " 00000000");
        else
          write(row, "00000000 " & to_hstring(mem_rdata));
        end if;
        writeline(output, row);
      end if;
      if trap = '1' or cycle = {CYCLES} then
        write(row, "@trap " & to_string(trap) & " at " & to_hstring(to_unsigned(cycle, 32)));
        writeline(output, row);
        done <= true;
      end if;
      cycle := cycle + 1;
    end if;
  end process;
end architecture;
"""


def check_checkout(checkout: Path) -> None:
    found = subprocess.run(["git", "-C", str(checkout), "rev-parse", "HEAD"],
                           capture_output=True, text=True, check=False).stdout.strip()
    if found != COMMIT:
        print(f"run_picorv32.py: the checkout is at {found or 'no commit'}, not {COMMIT}",
              file=sys.stderr)
        raise SystemExit(2)


# The VHDL takes the first matching item, as a simulation does. With the attribute Yosys may do
# anything on an overlap, in states the proof can't rule out; check_overlaps() looks for one.
def without_parallel_case(source: str) -> str:
    """The Verilog as a simulation reads it: no promise that only one case item matches."""
    source = re.sub(r"\(\*\s*parallel_case\s*\*\)", "", source)
    return re.sub(r"\bparallel_case\s*,\s*|\s*,\s*parallel_case\b", "", source)


def prove(workdir: Path, files: list[Path]) -> list[str]:
    errors = []
    (workdir / "gold.v").write_text(
        without_parallel_case((workdir / "picorv32.v").read_text()))
    gate = " ".join(str(f.relative_to(workdir)) for f in files)
    for module in MODULES:
        ok, log = run_equiv_v.run_eqy(workdir, f"run_{module}", module, "gold.v", gate,
                                      standard(files), unmatched=UNMATCHED,
                                      together=TOGETHER_SV.get(module, "")
                                      if standard(files) == "sv" else "")
        print(f"  {module}: {'PROVEN' if ok else 'NOT PROVEN'}", flush=True)
        if not ok:
            errors.append(f"{module}: not proven equivalent:\n{log[-3000:]}")
        elif module == "picorv32":
            errors += planted_proof_bug(workdir, files, gate)
    return errors


def planted_proof_bug(workdir: Path, files: list[Path], gate: str) -> list[str]:
    core = next(f for f in files if f.stem == "picorv32")
    good = core.read_text()
    find, replace = PLANTED_PROOF_SV if core.suffix == ".sv" else PLANTED_PROOF
    if find not in good:
        return [f"planted bug: {find!r} is not in the output"]
    core.write_text(good.replace(find, replace, 1))
    ok, log = run_equiv_v.run_eqy(workdir, "run_bug", "picorv32", "gold.v", gate, standard(files),
                                  unmatched=UNMATCHED)
    core.write_text(good)
    caught = not ok and "Failed to prove equivalence" in log
    print(f"  planted bug in the proof: {'caught' if caught else 'NOT caught'}", flush=True)
    return [] if caught else [f"planted bug was NOT refuted by the proof:\n{log[-3000:]}"]


def standard(files: list[Path]) -> str:
    """What the proof reads the output as."""
    return "sv" if files[0].suffix == ".sv" else "08"


def run_output(workdir: Path, gate: list[str]) -> list[str]:
    if gate[-1] == "tb.v":  # SystemVerilog, under the Verilog bench
        return simulate.run_verilog(workdir, gate)
    return simulate.run_vhdl(workdir, gate, "tb")


def simulate_core(workdir: Path, files: list[Path]) -> list[str]:
    errors = []
    for name, parameters in CONFIGURATIONS.items():
        multiplies = any(n in parameters for n in ("ENABLE_MUL", "ENABLE_FAST_MUL"))
        words = program.words(multiplies)
        (workdir / "tb.v").write_text(verilog_bench(words, parameters))
        (workdir / "tb.vhd").write_text(vhdl_bench(words, parameters))
        gold = simulate.run_verilog(workdir, ["picorv32.v", "tb.v"])
        bench = "tb.v" if standard(files) == "sv" else "tb.vhd"
        gate = [str(f.relative_to(workdir)) for f in files] + [bench]
        found = run_output(workdir, gate)
        difference = simulate.first_difference(gold, found)
        transfers = sum(line.startswith("@0") for line in gold)
        if not difference and not any(line.startswith("@trap 1") for line in gold):
            difference = "the program didn't run to its end"
        print(f"  {name}: {'DIFFERS' if difference else 'same'} over {transfers} transfers",
              flush=True)
        if difference:
            errors.append(f"{name}: {difference}")
        elif name == "default":
            errors += planted_bug(workdir, gate, gold)
    return errors


def planted_bug(workdir: Path, gate: list[str], gold: list[str]) -> list[str]:
    """The comparison must notice a changed core, or it says nothing about an unchanged one."""
    core = next(workdir / name for name in gate if Path(name).stem == "picorv32")
    good = core.read_text()
    find, replace = PLANTED_SV if core.suffix == ".sv" else PLANTED
    if find not in good:
        return [f"planted bug: {find!r} is not in the output"]
    core.write_text(good.replace(find, replace))
    caught = simulate.first_difference(gold, run_output(workdir, gate))
    core.write_text(good)
    print(f"  planted bug: {'caught' if caught else 'NOT caught'}", flush=True)
    return [] if caught else ["planted bug was NOT caught"]


def run_checked(workdir: Path, name: str, source: str) -> tuple[bool, str]:
    """Builds tb.v with `source` in Verilator, assertions on, and runs it."""
    (workdir / f"{name}.v").write_text(source)
    simulate.run(["verilator", "--binary", "--assert", "-Wno-fatal", "--top-module", "tb",
                  "--Mdir", name, "-j", "3", "tb.v", f"{name}.v"], workdir)
    result = subprocess.run([workdir / name / "Vtb"], cwd=workdir, capture_output=True,
                            text=True, check=False, timeout=600)
    return result.returncode == 0, result.stdout + result.stderr


def check_overlaps(workdir: Path) -> list[str]:
    checked = re.sub(PARALLEL_CASE,
                     lambda m: ("(* full_case *)" if m[1] else "") + m[2] + "unique0 case",
                     (workdir / "picorv32.v").read_text())
    if "parallel_case" in checked:
        return ["overlap check: a 'parallel_case' was not rewritten"]
    errors = []
    for name, parameters in CONFIGURATIONS.items():
        multiplies = any(n in parameters for n in ("ENABLE_MUL", "ENABLE_FAST_MUL"))
        (workdir / "tb.v").write_text(verilog_bench(program.words(multiplies), parameters))
        ok, log = run_checked(workdir, f"overlap_{name}", checked)
        ok = ok and "@trap 1" in log
        print(f"  {name}: {'no two case items matched' if ok else 'FAILED'}", flush=True)
        if not ok:
            errors.append(f"overlap check, {name}:\n{log[-3000:]}")
        elif name == "default":
            planted = checked.replace(*PLANTED_OVERLAP, 1)
            ok, log = run_checked(workdir, "overlap_bug", planted)
            caught = not ok and "multiple matches" in log
            print(f"  planted overlap: {'caught' if caught else 'NOT caught'}", flush=True)
            if not caught:
                errors.append(f"planted overlap was NOT caught:\n{log[-3000:]}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("checkout", type=Path, help="PicoRV32 at the pinned commit")
    parser.add_argument("--no-proof", action="store_true", help="only simulate")
    parser.add_argument("--to", choices=["vhdl", "sv"], default="vhdl", help="output language")
    args = parser.parse_args()
    for tool in ("ghdl", "yosys", "eqy", "iverilog", "vvp", "verilator"):
        if not shutil.which(tool):
            print(f"run_picorv32.py: {tool} is not on PATH", file=sys.stderr)
            return 2
    check_checkout(args.checkout)
    with tempfile.TemporaryDirectory(prefix="hb_picorv32_") as tmp_str:
        tmp = Path(tmp_str)
        shutil.copy(args.checkout / "picorv32.v", tmp / "picorv32.v")
        converted = run_equiv_v.convert(args.binary.resolve(), [tmp / "picorv32.v"],
                                        tmp / "out", [], args.to)
        files = converted if args.to == "sv" else run_equiv_v.analysis_order(converted)
        errors = [] if args.no_proof else prove(tmp, files)
        errors += simulate_core(tmp, files)
        errors += check_overlaps(tmp)
    if errors:
        for error in errors:
            print(error, file=sys.stderr)
        return 1
    print("PicoRV32 converts, and behaves as the Verilog does")
    return 0


if __name__ == "__main__":
    sys.exit(main())
