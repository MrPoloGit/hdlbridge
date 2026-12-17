#!/usr/bin/env python3
# run_equiv_v.py - formal equivalence check for Verilog input: VHDL, SystemVerilog or Verilog out.
# SPDX-License-Identifier: Apache-2.0
"""Proves tests/equiv/cases_v or cases_sv equivalent to hdlbridge's output without our parser
(yosys-slang reads SystemVerilog), and that a planted bug fails: bug.txt, or bug_v.txt for Verilog.
Case files: options, tristate, latches, ports_only, from_start, bug93.txt, bug_sv.txt."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
import run_equiv  # noqa: E402
import split_inouts  # noqa: E402

EQY_TEMPLATE = """\
[gold]
{gold_read}
prep -top {top}
flatten
prep -top {top}
{dealias}memory_collect
memory_map
{hide}
[gate]
{gate_read}
prep -top {top}
flatten
prep -top {top}
{purge}memory_collect
memory_map
{hide}
[match *]
{unmatched}gate-match /([A-Za-z_][A-Za-z0-9_]*):[0-9]+\\[([0-9]+)\\]/ \\1\\[\\2\\]
gold-match *

{collect}[strategy sby]
use sby
depth {depth}
engine smtbmc boolector
"""


# VHDL-93 output drives a read 'out' port through a signal of its own. EQY matches registers by
# name, so for that output the alias is removed and the register carries the port's name.
PURGE_ALIASES = "rename -hide w:*_i\nopt_clean\n"


# EQY assumes matched registers start equal, so a `from_start` file also asks for a bounded
# (not proven) comparison over that many cycles; undeclared starts are zero on both sides.
MITER_SCRIPT = """\
read_verilog {gold_files}
prep -top {top}
flatten
rename {top} gold
design -stash gold
{gate_read}
prep -top {top}
flatten
rename {top} gate
design -stash gate
design -copy-from gold -as gold gold
design -copy-from gate -as gate gate
miter -equiv -flatten -make_assert gold gate miter
hierarchy -top miter
memory_map
opt_clean
sat -seq {cycles} -set-init-zero -prove-asserts -verify miter
"""


def read_gate(top: str, gate: str, std: str, latches: str) -> str:
    """The commands that read the output: Verilog, SystemVerilog by slang, or VHDL through GHDL."""
    if std == "verilog":
        return f"read_verilog {gate}"
    if std == "sv":
        return f"plugin -i slang\nread_slang {gate} --top {top}"
    return f"plugin -i ghdl\nghdl --std={std} {latches}{gate} -e {top}"


def run_from_start(workdir: Path, top: str, gold: str, gate: str, cycles: int, std: str,
                   latches: str = "") -> tuple[bool, str]:
    (workdir / "start.ys").write_text(MITER_SCRIPT.format(
        top=top, gold_files=gold, gate_read=read_gate(top, gate, std, latches), cycles=cycles))
    result = run_equiv.subprocess.run(
        ["yosys", "-q", "-l", "start.log", "start.ys"],
        cwd=workdir, capture_output=True, text=True, check=False,
    )
    return result.returncode == 0, result.stdout + result.stderr


def convert(binary: Path, sources: list[Path], outdir: Path, options: list[str],
            to: str = "vhdl") -> list[Path]:
    result = run_equiv.subprocess.run(
        [str(binary), "--to", to, *options, *(str(s) for s in sources), "-o", str(outdir)],
        capture_output=True, text=True, check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"hdlbridge failed on {sources}:\n{result.stdout}{result.stderr}")
    return sorted(outdir.glob({"verilog": "*.v", "sv": "*.sv", "vhdl": "*.vhd"}[to]))


def analysis_order(files: list[Path]) -> list[Path]:
    """The files with every instantiated entity ahead of the files that use it."""
    by_name = {f.stem.lower(): f for f in files}
    order: list[Path] = []

    def visit(path: Path) -> None:
        if path in order:
            return
        for used in re.findall(r"entity work\.(\w+)", path.read_text()):
            visit(by_name[used.lower()])
        order.append(path)

    for path in files:
        visit(path)
    return order


def without_inouts(workdir: Path, side: str, top: str, read: str) -> str:
    """The command that reads one side of a proof, its inout ports split."""
    netlist = workdir / f"{side}.json"
    # Basic gates, merged alike on both sides: merged on one only, a gate becomes a false cut.
    (workdir / f"{side}.ys").write_text(
        f"{read}\nprep -top {top}\nflatten\ntribuf\nsimplemap\nopt_merge\nopt_clean\n"
        f"write_json {netlist.name}\n")
    result = run_equiv.subprocess.run(["yosys", "-q", f"{side}.ys"], cwd=workdir,
                                      capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"reading the {side} side failed:\n{result.stdout}{result.stderr}")
    design = json.loads(netlist.read_text())
    split_inouts.split_inouts(design, top)
    netlist.write_text(json.dumps(design))
    return f"read_json {netlist.name}"


def run_eqy(workdir: Path, name: str, top: str, gold: str, gate: str, std: str,
            hide: str = "", latches: str = "", unmatched: tuple[str, ...] = (),
            tristate: bool = False, together: str = "") -> tuple[bool, str]:
    """`unmatched` names signals EQY must not cut the circuit at: they stay logic.
    Signals matching `together` are proven in one partition."""
    gold_read = f"read_verilog {gold}"
    dealias = ""
    if std == "sv":  # slang names a port's alias its own way: both sides drop the unused ones
        dealias = "opt_clean -purge\n"
    if gold.endswith(".sv"):
        # slang buffers an instance's port alias the other way round, and EQY would cut both
        # names apart; purging the unused one leaves the outputs to be compared.
        dealias = "opt_clean -purge\n"
        gold_read = f"plugin -i slang\nread_slang {gold} --top {top}"
    gate_read = read_gate(top, gate, std, latches)
    if tristate:
        gold_read = without_inouts(workdir, "gold", top, gold_read)
        gate_read = without_inouts(workdir, "gate", top, gate_read)
    (workdir / "equiv.eqy").write_text(EQY_TEMPLATE.format(
        top=top, depth=5, gold_read=gold_read, dealias=dealias, gate_read=gate_read, hide=hide,
        purge=PURGE_ALIASES if std == "93c" else "opt_clean -purge\n" if std == "sv" else "",
        unmatched="".join(f"gold-nomatch {pattern}\n" for pattern in unmatched),
        collect=f"[collect {top}]\ngroup {together}\n\n" if together else ""))
    result = run_equiv.subprocess.run(
        ["eqy", "-f", "-d", name, "equiv.eqy"],
        cwd=workdir, capture_output=True, text=True, check=False,
    )
    return result.returncode == 0, result.stdout + result.stderr


def run_case(binary: Path, case_dir: Path, is_93: bool, to: str = "vhdl") -> list[str]:
    top = case_dir.name
    sources = sorted(case_dir.glob("design*.v")) or sorted(case_dir.glob("design*.sv"))
    with tempfile.TemporaryDirectory(prefix=f"hb_equiv_v_{top}_") as tmp_str:
        tmp = Path(tmp_str)
        extra = case_dir / "options"
        options = extra.read_text().split() if extra.exists() else []
        options += ["--std", "93"] if is_93 else []
        std = "93c" if is_93 else "08"
        is_vhdl = to == "vhdl"
        std = std if is_vhdl else to
        if not is_vhdl:  # a directory of its own: the outputs may be named like the sources
            written = convert(binary, sources, tmp / "out", options, to)
            outputs = [f"out/{v.name}" for v in written]
        else:
            written = analysis_order(convert(binary, sources, tmp, options))
            outputs = [v.name for v in written]
        for source in case_dir.iterdir():  # sources, and any file they read
            if source.suffix not in (".txt", "") and source.is_file():  # not the markers
                shutil.copy(source, tmp / source.name)
        gold = " ".join(s.name for s in sources)
        gate = " ".join(outputs)
        # As in run_equiv.py: a `ports_only` file hides internal names, so EQY matches ports alone.
        # `ports_only93`: the same for VHDL-93 alone, where stand-in signals hide a register.
        is_ports_only = (case_dir / "ports_only").exists() or (
            is_93 and (case_dir / "ports_only93").exists())
        hide = run_equiv.HIDE_INTERNAL if is_ports_only else ""
        # GHDL refuses a latch unless told to allow it: only a case that means one says so.
        latches = "--latches " if (case_dir / "latches").exists() else ""
        tristate = (case_dir / "tristate").exists()
        ok, log = run_eqy(tmp, "run_good", top, gold, gate, std, hide, latches, tristate=tristate)
        if not ok:
            return [f"{top}: equivalence check failed:\n{log[-6000:]}"]
        marker = case_dir / "from_start"
        cycles = int(marker.read_text().split()[0]) if marker.exists() else 0
        if cycles:
            ok, log = run_from_start(tmp, top, gold, gate, cycles, std, latches)
            if not ok:
                return [f"{top}: differs within {cycles} cycles of the start:\n{log[-6000:]}"]
        own = case_dir / "bug93.txt"  # where VHDL-93 spells the planted place differently
        planted = own if is_93 and own.exists() else case_dir / "bug.txt"
        planted = planted if is_vhdl else case_dir / "bug_v.txt"
        # Where SystemVerilog spells the planted place differently from Verilog.
        if to == "sv" and (case_dir / "bug_sv.txt").exists():
            planted = case_dir / "bug_sv.txt"
        lines = planted.read_text().splitlines()
        suffix = {"verilog": ".v", "sv": ".sv", "vhdl": ".vhd"}[to]
        target = (tmp if is_vhdl else tmp / "out") / f"{top}{suffix}"
        good = target.read_text()
        mutated = good.replace(lines[0], lines[1], 1)
        if mutated == good:
            return [f"{top}: planted-bug check found nothing to mutate ({lines[0]!r})"]
        target.write_text(mutated)
        if cycles:  # the planted bug is in a starting value, which only this check sees
            caught, bug_log = run_from_start(tmp, top, gold, gate, cycles, std, latches)
            if caught:
                return [f"{top}: planted bug was NOT caught from the start:\n{bug_log[-6000:]}"]
            if "proof did fail" not in bug_log:
                return [f"{top}: the planted bug broke the run:\n{bug_log[-3000:]}"]
            return []
        bug_ok, bug_log = run_eqy(tmp, "run_bug", top, gold, gate, std, hide, latches,
                                  tristate=tristate)
        if bug_ok:
            return [f"{top}: planted bug was NOT caught:\n{bug_log[-6000:]}"]
        if "Failed to prove equivalence" not in bug_log and "FAIL" not in bug_log:
            return [f"{top}: the planted bug broke the run instead of being refuted:\n"
                    f"{bug_log[-6000:]}"]
    return []


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("--cases-dir", type=Path, default=Path(__file__).parent / "cases_v")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--std93", action="store_true", help="convert to VHDL-93")
    output.add_argument("--to", choices=["vhdl", "verilog", "sv"], default="vhdl")
    parser.add_argument("cases", nargs="*", help="only these cases")
    args = parser.parse_args()
    run_equiv.require_tools()
    binary = args.binary.resolve()
    case_dirs = sorted(p for p in args.cases_dir.iterdir()
                       if p.is_dir() and (not args.cases or p.name in args.cases))
    errors: list[str] = []
    for case_dir in case_dirs:
        print(f"-- {case_dir.name} --", flush=True)
        try:
            errors.extend(run_case(binary, case_dir, args.std93, args.to))
        except RuntimeError as problem:
            errors.append(f"{case_dir.name}: {problem}")
    if errors:
        for error in errors:
            print(error, file=sys.stderr)
        print(f"{len(errors)} of {len(case_dirs)} case(s) failed", file=sys.stderr)
        return 1
    print(f"{len(case_dirs)} Verilog equivalence case(s) passed, each planted bug caught")
    return 0


if __name__ == "__main__":
    sys.exit(main())
