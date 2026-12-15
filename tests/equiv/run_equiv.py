#!/ usr / bin / env python3
#run_equiv.py - cross - tool formal equivalence check for hdlbridge output.
#SPDX - License - Identifier : Apache - 2.0
"""Proves each tests/equiv/cases design (read by GHDL) equivalent to hdlbridge's SystemVerilog (read
by yosys-slang), so not through our parser, and requires a planted bug to fail the proof.
Needs `ghdl`, `yosys` and `eqy` on PATH."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# Each step is a no-op unless its case needs it: 'flatten' for submodules, 'memory_map' for arrays
# (the sides name ROMs differently), '-frelaxed' for a non-protected shared variable, '--latches'
# so GHDL builds the latches a case is about.
EQY_TEMPLATE = """\
[gold]
plugin -i ghdl
ghdl --std=08 -frelaxed --latches gold.vhd -e {top}
prep -top {top}
flatten
prep -top {top}
memory_collect
memory_map
{hide}
[gate]
plugin -i slang
read_slang {gate_files} --top {top}
prep -top {top}
memory_collect
memory_map
{hide}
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


# A case's `ports_only` file hides internal names, so EQY matches ports alone: in pass-through
# hierarchies the sides cut at different aliases of one net, which EQY treats as independent.
HIDE_INTERNAL = "rename -hide w:* x:* %d\n"


def run_eqy(workdir: Path, run_name: str, top: str, gate_files: str,
           depth: int = 5, hide: str = "") -> tuple[bool, str]:
    (workdir / "equiv.eqy").write_text(
        EQY_TEMPLATE.format(top=top, depth=depth, gate_files=gate_files, hide=hide))
    result = subprocess.run(
        ["eqy", "-f", "-d", run_name, "equiv.eqy"],
        cwd=workdir,
        capture_output=True,
        text=True,
        check=False,
    )
    return result.returncode == 0, result.stdout + result.stderr


EXTRA_ARGS: list[str] = []  # set by --opt: the same cases, converted another way


def convert(binary: Path, vhds: list[Path], outdir: Path) -> list[Path]:
    result = subprocess.run(
        [str(binary), "--to", "sv", *EXTRA_ARGS, *(str(v) for v in vhds), "-o", str(outdir)],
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

# The default planted bug inverts the first reset comparison. A case without one (e.g. purely
# combinational) gives its own bug.txt: the text to find, then its replacement.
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
    # Usually just design.vhd; a multi-file case adds more .vhd files. Each entity with a body
    # converts to its own <name>.sv (usually only `{top}.sv`), all of them passed to yosys-slang.
    design_files = sorted(case_dir.glob("design*.vhd"))
    with tempfile.TemporaryDirectory(prefix=f"hb_equiv_{top}_") as tmp_str:
        tmp = Path(tmp_str)
        svs = convert(binary, design_files, tmp)  # already written directly into `tmp`
        shutil.copy(case_dir / "gold.vhd", tmp / "gold.vhd")
        gate_files = " ".join(sv.name for sv in svs)
        hide = HIDE_INTERNAL if (case_dir / "ports_only").exists() else ""

        ok, log = run_eqy(tmp, "run_good", top, gate_files, hide=hide)
        if not ok:
            errors.append(f"{top}: equivalence check failed:\n{log}")
            return errors

        # A deliberately wrong edit of our output must make the check fail, or a pass means nothing
        # (docs/PLAN.md section 8). Always applied to `{top}.sv`, which every case has.
        target = tmp / f"{top}.sv"
        find, replace = load_bug_mutation(case_dir)
        good_sv = target.read_text()
        mutated_sv = good_sv.replace(find, replace, 1)
        if mutated_sv == good_sv:
            errors.append(f"{top}: planted-bug check found nothing to mutate in {target.name} "
                          f"(looked for {find!r})")
            return errors
        target.write_text(mutated_sv)

        bug_ok, bug_log = run_eqy(tmp, "run_bug", top, gate_files, hide=hide)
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
    parser.add_argument("--opt", action="append", default=[], help="passed to hdlbridge")
    args = parser.parse_args()
    for option in args.opt:
        EXTRA_ARGS.extend(["--opt", option])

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
