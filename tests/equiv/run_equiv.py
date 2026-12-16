#!/ usr / bin / env python3
#run_equiv.py - cross - tool formal equivalence check for hdlbridge output.
#SPDX - License - Identifier : Apache - 2.0
"""Proves each tests/equiv/cases design (read by GHDL) equivalent to hdlbridge's SystemVerilog (read
by yosys-slang) or, with `--to verilog`, Verilog-2005 (read by Yosys), so not through our parser,
and requires a planted bug to fail the proof. Needs `ghdl`, `yosys` and `eqy` on PATH."""

from __future__ import annotations

import argparse
import json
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
{gate_read}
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


TARGET = "sv"  # set by --to: 'sv' or 'verilog'
GATE_READ = {
    "sv": "plugin -i slang\nread_slang {files} --top {top}",
    "verilog": "read_verilog -defer {files}\nhierarchy -check -top {top}\nflatten",
}
SUFFIX = {"sv": ".sv", "verilog": ".v"}


# With `record=flatten` the gate's top has one port per record field where GHDL's has one vector.
# `wrap.v` is a top of the gold's own port shape around the gate's, so the proof still compares
# like with like: it is built from the two port lists, so it is not itself a thing to trust.
WRAPPED_READ = (
    "read_verilog -defer {files}\nhierarchy -check -top {top}\nrename {top} {top}_flat\n"
    "read_verilog wrap.v\nhierarchy -check -top {top}\nflatten"
)


def port_list(workdir: Path, script: str, top: str) -> list[tuple[str, str, int]]:
    """(name, direction, width) of `top`'s ports, in declaration order, as Yosys reads them."""
    subprocess.run(["yosys", "-q", "-p", f"{script}; proc; write_json ports.json"], cwd=workdir,
                   capture_output=True, text=True, check=True)
    ports = json.loads((workdir / "ports.json").read_text())["modules"][top]["ports"]
    return [(name, p["direction"], len(p["bits"])) for name, p in ports.items()]


def write_wrapper(workdir: Path, top: str, gate_files: str, array_split: bool) -> None:
    gold = port_list(workdir, f"plugin -i ghdl; ghdl --std=08 -frelaxed --latches gold.vhd -e {top}"
                              f"; prep -top {top}", top)
    gate = port_list(workdir, f"read_verilog -defer {gate_files}; hierarchy -top {top}", top)
    # GHDL names the pieces of a record port `rec[field]`, the gate `rec_field`. An array port is
    # one vector in GHDL: its split pieces `name_<index>` run from the high bits down.
    declared, hooked = [], []
    for name, direction, width in gold:
        declared.append(f"    {direction} wire [{width - 1}:0] \\{name} ")
        gate_name = name
        if name.endswith("]") and "[" in name:
            base, field = name[:-1].split("[", 1)
            gate_name = f"{base}_{field}"
        if any(g[0] == gate_name and g[2] == width for g in gate):
            hooked.append(f"        .{gate_name}(\\{name} )")
            continue
        pieces = [g for g in gate if g[0].startswith(name + "_")]
        if array_split:
            high = width - 1
            for gname, _, gwidth in pieces:
                hooked.append(f"        .{gname}(\\{name} [{high}:{high - gwidth + 1}])")
                high -= gwidth
            continue
        raise RuntimeError(f"{top}: no gate port {gate_name} of {width} bits for {name}")
    text = (f"module {top} (\n" + ",\n".join(declared) + f"\n);\n    {top}_flat dut (\n"
            + ",\n".join(hooked) + "\n    );\nendmodule\n")
    (workdir / "wrap.v").write_text(text)


def run_eqy(workdir: Path, run_name: str, top: str, gate_files: str,
           depth: int = 5, hide: str = "", wrapped: bool = False) -> tuple[bool, str]:
    reader = WRAPPED_READ if wrapped else GATE_READ[TARGET]
    gate_read = reader.format(files=gate_files, top=top)
    (workdir / "equiv.eqy").write_text(
        EQY_TEMPLATE.format(top=top, depth=depth, gate_read=gate_read, hide=hide))
    result = subprocess.run(
        ["eqy", "-f", "-d", run_name, "equiv.eqy"],
        cwd=workdir,
        capture_output=True,
        text=True,
        check=False,
    )
    return result.returncode == 0, result.stdout + result.stderr


EXTRA_ARGS: list[str] = []  # set by --opt: the same cases, converted another way


def convert(binary: Path, vhds: list[Path], outdir: Path, case_opts: list[str]) -> list[Path]:
    result = subprocess.run(
        [str(binary), "--to", TARGET, *EXTRA_ARGS, *case_opts, *(str(v) for v in vhds),
         "-o", str(outdir)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"hdlbridge failed on {vhds}:\n{result.stdout}{result.stderr}")
    outputs = sorted(outdir.glob(f"*{SUFFIX[TARGET]}"))
    if not outputs:
        raise RuntimeError(f"expected at least one {SUFFIX[TARGET]} output for {vhds}, got none")
    return outputs

# The default planted bug inverts the first reset comparison. A case without one (e.g. purely
# combinational) gives its own bug.txt: the text to find, then its replacement.
DEFAULT_BUG_FIND = "1'b1) begin"
DEFAULT_BUG_REPLACE = "1'b0) begin"


def load_bug_mutation(case_dir: Path) -> tuple[str, str]:
    bug_file = case_dir / "bug.txt"
    if TARGET == "verilog" and (case_dir / "bug_v.txt").exists():
        bug_file = case_dir / "bug_v.txt"  # the Verilog text differs from the SV text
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
        # `verilog_opts.txt`: options a case needs only for Verilog output, one per line.
        opts_file = case_dir / "verilog_opts.txt"
        case_opts: list[str] = []
        if TARGET == "verilog" and opts_file.exists():
            for line in opts_file.read_text().split():
                case_opts += ["--opt", line]
        svs = convert(binary, design_files, tmp, case_opts)  # written directly into `tmp`
        shutil.copy(case_dir / "gold.vhd", tmp / "gold.vhd")
        gate_files = " ".join(sv.name for sv in svs)
        hide = HIDE_INTERNAL if (case_dir / "ports_only").exists() else ""
        split_arrays = "array-port=split" in case_opts + EXTRA_ARGS
        wrapped = TARGET == "verilog" and (split_arrays or "record=flatten" in case_opts + EXTRA_ARGS)
        if wrapped:
            write_wrapper(tmp, top, gate_files, split_arrays)

        ok, log = run_eqy(tmp, "run_good", top, gate_files, hide=hide, wrapped=wrapped)
        if not ok:
            errors.append(f"{top}: equivalence check failed:\n{log}")
            return errors

        # A deliberately wrong edit of our output must make the check fail, or a pass means nothing
        # (docs/PLAN.md section 8). Always applied to `{top}.sv`, which every case has.
        target = tmp / f"{top}{SUFFIX[TARGET]}"
        find, replace = load_bug_mutation(case_dir)
        good_sv = target.read_text()
        mutated_sv = good_sv.replace(find, replace, 1)
        if mutated_sv == good_sv:
            errors.append(f"{top}: planted-bug check found nothing to mutate in {target.name} "
                          f"(looked for {find!r})")
            return errors
        target.write_text(mutated_sv)

        bug_ok, bug_log = run_eqy(tmp, "run_bug", top, gate_files, hide=hide, wrapped=wrapped)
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
    parser.add_argument("--to", choices=sorted(GATE_READ), default="sv", help="output language")
    args = parser.parse_args()
    global TARGET
    TARGET = args.to
    for option in args.opt:
        EXTRA_ARGS.extend(["--opt", option])

    require_tools()

    case_dirs = sorted(p for p in args.cases_dir.iterdir() if p.is_dir())
    skipped = [c for c in case_dirs if args.to == "sv" and (c / "verilog_only").exists()]
    case_dirs = [c for c in case_dirs if c not in skipped]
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
    for case_dir in skipped:
        print(f"skipped {case_dir.name}: Verilog output only (GHDL splits a record port as "
              "'record=flatten' does, not as SV's one struct)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
