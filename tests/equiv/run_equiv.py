#!/ usr / bin / env python3
#run_equiv.py - cross - tool formal equivalence check for hdlbridge output.
#SPDX - License - Identifier : Apache - 2.0
"""For each case under tests/equiv/cases: converts design.vhd with
hdlbridge, then asks EQY to formally prove that the original VHDL (read
independently by GHDL) and the generated SystemVerilog (read
independently by Yosys's slang plugin) compute the same thing -- neither
side goes through hdlbridge's own parser, so a bug in it can't hide from
both sides at once (docs/PLAN.md section 8).

Also runs a planted-bug check per case: a deliberately wrong mutation of
hdlbridge's own output must make the check fail, so a pass here is known
to mean something, not just that the check is vacuous. The default
mutation inverts a reset comparison; a case without one provides its own
in a two-line bug.txt (the text to find, then its replacement).

Needs `ghdl`, `yosys` and `eqy` on PATH (e.g. from oss-cad-suite); not
run as part of `make test`, since those tools aren't assumed available
everywhere. See docs/CHECKLIST.md M2.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

#The gold side 's own explicit ' flatten ' (plus a second ' prep' pass to
#clean up and canonicalize what it exposes) matters only for a case
#that instantiates a submodule(docs / CHECKLIST.md M4's "instances, port
#maps ") -- a no-op otherwise. Without it, GHDL's own synthesis keeps
#each instantiated submodule as a real, separate hierarchical cell,
#while yosys - slang 's ' read_slang' always fully elaborates the whole
#design flat, with no submodule cells at all, even before 'prep' runs
#at all(confirmed directly : dumping the gate side's RTLIL right after
#'read_slang', with no other command run yet, already shows no
#hierarchy).That mismatch is harmless for every real, externally
#meaningful signal-- confirmed directly : without this, every data
#signal(e.g.'mid', 'dout') still proved equivalent-- but defeats
#EQY's own partitioning step specifically for a purely-internal,
#pass - through wire at a submodule boundary(its instance 's own ' clk'
#port), which it still tries to match by name across both sides.
#Flattening the gold side first removes the hierarchy that partition
#would otherwise come from, on both sides alike.
#
#'memory_collect; memory_map' on both sides matters only for a case
#with a never - written, constant - initialized array(docs / CHECKLIST.md
#M4 's "memory init") -- a no-op otherwise. Without it, EQY' s own
#partitioning step fails outright("Can't find cell \\rom in gold
#circuit "): confirmed directly by dumping each side's own RTLIL that
#GHDL 's synthesis turns such a signal into a ' $mem_v2' cell with an
#internal, auto - generated name('\\:13', not '\\rom'; the original
#'rom' wire survives only as a vestigial constant), while yosys - slang's
#'read_slang' keeps the cell named '\\rom' directly -- a real naming
#mismatch between the two tools' own synthesis, not a hdlbridge bug.
#'memory_map' sidesteps the naming mismatch entirely by lowering the
#memory cell to plain muxes and a register on both sides before
#partitioning ever runs, so there 's no ' $mem' cell left for either side
#to name differently in the first place; confirmed this resolves the
#"memory_init" case and is harmless for every case without one.
#
#'-frelaxed' on the gold side's own ghdl invocation matters only for a
#case with a 'shared variable' of an ordinary(non - protected) type
#(docs / CHECKLIST.md M4's "shared variables") -- a no-op otherwise.
#Without it, GHDL's own `--std=08` strict-VHDL-2008 analysis rejects
#that declaration outright("type of a shared variable must be a
#protected type "): confirmed directly. This is GHDL correctly enforcing
#a real LRM - 2008 deprecation, not a hdlbridge bug-- the pre - 2000
#"shared variable of an ordinary type" idiom this bullet actually
#targets(the only form any synthesis tool, this one included, can map
#to hardware at all; a protected type has no such mapping) is still
#valid VHDL, just one `- frelaxed` (GHDL's own documented escape hatch
#for exactly this sort of relaxed - vs - strict rule) is needed to analyze.
EQY_TEMPLATE = """\
[gold]
plugin -i ghdl
ghdl --std=08 -frelaxed gold.vhd -e {top}
prep -top {top}
flatten
prep -top {top}
memory_collect
memory_map

[gate]
plugin -i slang
read_slang {gate_files} --top {top}
prep -top {top}
memory_collect
memory_map

[strategy sby]
use sby
depth {depth}
engine smtbmc boolector
"""


def require_tools() -> None:
    missing = [t for t in ("ghdl", "yosys", "eqy") if shutil.which(t) is None]
    if missing:
        print(
            f"error: {', '.join(missing)} not found on PATH. Install oss-cad-suite "
            "(GHDL, Yosys, EQY) and add its bin/ directory to PATH.",
            file=sys.stderr,
        )
        sys.exit(1)


def run_eqy(workdir: Path, run_name: str, top: str, gate_files: str,
           depth: int = 5) -> tuple[bool, str]:
    (workdir / "equiv.eqy").write_text(
        EQY_TEMPLATE.format(top=top, depth=depth, gate_files=gate_files))
    result = subprocess.run(
        ["eqy", "-f", "-d", run_name, "equiv.eqy"],
        cwd=workdir,
        capture_output=True,
        text=True,
        check=False,
    )
    return result.returncode == 0, result.stdout + result.stderr


def convert(binary: Path, vhds: list[Path], outdir: Path) -> list[Path]:
    result = subprocess.run(
        [str(binary), "--to", "sv", *(str(v) for v in vhds), "-o", str(outdir)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"hdlbridge failed on {vhds}:\n{result.stdout}{result.stderr}")
    outputs = sorted(outdir.glob("*.sv"))
    if not outputs:
        raise RuntimeError(f"expected at least one .sv output for {vhds}, got none")
    return outputs

# : The default planted - bug mutation : invert the first reset comparison.
# : Works for every clocked - reset case so far; a case without one(e.g.a
# : purely combinational design) provides its own in bug.txt instead --
# : two lines, the text to find and its replacement.
DEFAULT_BUG_FIND = "1'b1) begin"
DEFAULT_BUG_REPLACE = "1'b0) begin"


def load_bug_mutation(case_dir: Path) -> tuple[str, str]:
    bug_file = case_dir / "bug.txt"
    if not bug_file.exists():
        return DEFAULT_BUG_FIND, DEFAULT_BUG_REPLACE
    lines = bug_file.read_text().splitlines()
    if len(lines) != 2:
        raise RuntimeError(f"{bug_file}: expected exactly two lines (find, replace)")
    return lines[0], lines[1]


def run_case(binary: Path, case_dir: Path) -> list[str]:
    top = case_dir.name
    errors: list[str] = []
#Usually just design.vhd; a case needing a separate package file(a
#multi - file "dependency search" case, docs / CHECKLIST.md M4) adds
#design_ *.vhd files of its own, given to hdlbridge alongside it.Each
#entity with a body converts to its own.sv output-- usually just
#one(named `{top}.sv`, since `top` is always the case's own, single
#top - level entity), but an "instances, port maps" case (M4)that
#instantiates another entity gets one.sv per entity in the whole
#hierarchy, all of which have to reach yosys - slang for it to resolve
#the instantiation(s); each keeps its own name(never renamed to a
#fixed "gate.sv" the way a single - output case used to be internally,
#since there's no longer one single file to rename this way).
    design_files = sorted(case_dir.glob("design*.vhd"))
    with tempfile.TemporaryDirectory(prefix=f"hb_equiv_{top}_") as tmp_str:
        tmp = Path(tmp_str)
        svs = convert(binary, design_files, tmp)  # already written directly into `tmp`
        shutil.copy(case_dir / "gold.vhd", tmp / "gold.vhd")
        gate_files = " ".join(sv.name for sv in svs)

        ok, log = run_eqy(tmp, "run_good", top, gate_files)
        if not ok:
            errors.append(f"{top}: equivalence check failed:\n{log}")
            return errors

#Planted - bug check(docs / PLAN.md section 8) : a deliberately wrong
#mutation of hdlbridge's own (already-proved-equivalent) output
#must make the check fail.If EQY can't tell the difference, the
#check above isn't trustworthy. Always applied to `{top}.sv`
#specifically(the one file every case is guaranteed to have,
#whatever else it instantiates).
        target = tmp / f"{top}.sv"
        find, replace = load_bug_mutation(case_dir)
        good_sv = target.read_text()
        mutated_sv = good_sv.replace(find, replace, 1)
        if mutated_sv == good_sv:
            errors.append(f"{top}: planted-bug check found nothing to mutate in {target.name} "
                          f"(looked for {find!r})")
            return errors
        target.write_text(mutated_sv)

        bug_ok, bug_log = run_eqy(tmp, "run_bug", top, gate_files)
        if bug_ok:
            errors.append(
                f"{top}: planted-bug check did NOT catch the planted bug "
                f"(equivalence was wrongly reported as proved):\n{bug_log}"
            )
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("--cases-dir", type=Path, default=Path(__file__).parent / "cases")
    args = parser.parse_args()

    require_tools()

    case_dirs = sorted(p for p in args.cases_dir.iterdir() if p.is_dir())
    if not case_dirs:
        print(f"no equivalence cases found under {args.cases_dir}", file=sys.stderr)
        return 1

    binary = args.binary.resolve()
    all_errors: list[str] = []
    for case_dir in case_dirs:
        print(f"-- {case_dir.name} --")
        all_errors.extend(run_case(binary, case_dir))

    if all_errors:
        for error in all_errors:
            print(error, file=sys.stderr)
        print(f"{len(all_errors)} equivalence check(s) failed", file=sys.stderr)
        return 1

    print(f"{len(case_dirs)} equivalence case(s) passed (gold proved equivalent to hdlbridge's "
          "output, and each case's planted-bug mutation was correctly caught)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
