#!/usr/bin/env python3
# run_ibex.py - converts the Ibex core to Verilog and proves it, module by module.
# SPDX-License-Identifier: Apache-2.0
"""Converts submodules/ibex, compiles the output with Icarus, and proves each module against its
SystemVerilog as yosys-slang reads it; a planted bug must be caught. NOTRUN is never a pass.
Needs yosys, eqy and iverilog on PATH."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PRIM = "vendor/lowrisc_ip/ip/prim/rtl"
INCLUDES = [PRIM, "vendor/lowrisc_ip/dv/sv/dv_utils"]
PACKAGES = ["rtl/ibex_pkg.sv", "rtl/ibex_cheriot_pkg.sv", f"{PRIM}/prim_util_pkg.sv",
            f"{PRIM}/prim_count_pkg.sv", f"{PRIM}/prim_cipher_pkg.sv"]
# Left out: the tracer and the testbench top, the lockstep shell, and the FPGA and latch register
# files, which stand in for the flip-flop one.
SKIPPED = ("_pkg", "tracer", "lockstep", "ibex_top", "fpga", "latch")
PRIMITIVES = [
    f"{PRIM}/prim_secded_inv_{size}_{kind}.sv"
    for size in ("39_32", "64_57", "28_22") for kind in ("enc", "dec")
] + [
    f"{PRIM}/prim_fifo_sync.sv", f"{PRIM}/prim_fifo_sync_cnt.sv", f"{PRIM}/prim_lfsr.sv",
    f"{PRIM}/prim_count.sv", "vendor/pulp_common_cells/rtl/stream_fork.sv",
    "vendor/pulp_common_cells/rtl/stream_join_dynamic.sv",
    "vendor/lowrisc_ip/ip/prim_generic/rtl/prim_buf.sv",
    "vendor/lowrisc_ip/ip/prim_generic/rtl/prim_flop.sv",
]
TOP = "ibex_core"
# Proven with the parameters Ibex gives them: at their defaults these have no outputs at all.
PARAMETERS = {"stream_fork": {"N_OUP": 2}, "stream_join_dynamic": {"N_INP": 2}}
# The module a bug is planted in, what is replaced, and with what.
PLANTED = ("ibex_counter", " + ", " - ")

EQY = """\
[gold]
plugin -i slang
read_slang {flags} {sources} --top {module} {gold_parameters}
prep -top {module}
flatten
prep -top {module}
# slang buffers a port alias the other way round from Yosys, and EQY would cut both names apart.
opt_clean -purge
memory_collect
memory_map

[gate]
read_verilog -defer {outputs}
{gate_parameters}prep -top {module}
flatten
prep -top {module}
memory_collect
memory_map

[match *]
gate-match /([A-Za-z_][A-Za-z0-9_]*):[0-9]+\\[([0-9]+)\\]/ \\1\\[\\2\\]
gold-match *

[strategy sby]
use sby
depth 5
engine smtbmc boolector
"""


# Yosys pairs the two sides' signals by name and proves the registers by induction. Asynchronous
# resets are made synchronous for the solver. EQY takes over where this gives no answer.
INDUCTION = """\
plugin -i slang
read_slang {flags} {sources} --top {module} {gold_parameters}
prep -top {module}
flatten
async2sync
opt_clean -purge
memory_map
rename {module} gold
design -stash gold
read_json gate.json
async2sync
opt_clean -purge
memory_map
rename {module} gate
design -stash gate
design -copy-from gold -as gold gold
design -copy-from gate -as gate gate
equiv_make gold gate equiv
hierarchy -top equiv
equiv_simple
equiv_induct
equiv_status -assert
"""


# The output as Yosys's own Verilog reader elaborates it, flattened.
ELABORATE = """\
read_verilog -defer {outputs}
{gate_parameters}prep -top {module}
flatten
prep -top {module}
write_json gate.json
design -reset
plugin -i slang
read_slang {flags} {sources} --top {module} {gold_parameters}
prep -top {module}
flatten
write_json gold.json
"""


def elaborate_gate(values: dict[str, str], outputs: list[Path], work: Path, timeout: int,
                   memory: int) -> str:
    """Writes gate.json; returns what went wrong, or nothing. Yosys gives an 'else if' generate
    chain a 'genblkN' scope that IEEE 1364 doesn't, so registers would not pair by name."""
    (work / "gate.ys").write_text(ELABORATE.format(**values))
    code, output = run(["yosys", "-q", "gate.ys"], work, timeout, memory)
    if code != 0:
        errors = [line for line in output.splitlines() if "ERROR" in line]
        return errors[0][:160] if errors else output[-160:]
    labels = {label for p in outputs for label in re.findall(r"begin : (genblk\d+)", p.read_text())}
    netlist = work / "gate.json"
    design = json.loads(re.sub(r"\b(genblk\d+)\.",
                               lambda m: m[0] if m[1] in labels else "", netlist.read_text()))
    gold = json.loads((work / "gold.json").read_text())["modules"][values["module"]]["netnames"]
    for module in design["modules"].values():
        join_words(module["netnames"], gold)
    netlist.write_text(json.dumps(design))
    return ""


def join_words(netnames: dict, gold: dict) -> None:
    """slang may hold an unpacked array of registers as one vector where Yosys has words 'a[0]'.
    Adds 'a' over the words, word 0 highest as for '[0:N-1]': induction has to prove it equal."""
    words: dict[str, dict[int, list]] = {}
    for name, net in netnames.items():
        if found := re.fullmatch(r"(.*)\[(\d+)\]", name):
            words.setdefault(found[1], {})[int(found[2])] = net["bits"]
    for base, parts in words.items():
        only_whole = base in gold and f"{base}[0]" not in gold
        if only_whole and base not in netnames and sorted(parts) == list(range(len(parts))):
            bits = [bit for index in sorted(parts, reverse=True) for bit in parts[index]]
            kept = {"keep": "1".rjust(32, "0")}  # or 'opt_clean -purge' drops the second name
            netnames[base] = {"hide_name": 0, "bits": bits, "attributes": kept}


def gold_copy(ibex: Path, into: Path) -> list[str]:
    """The sources for the gold side, without 'unique' and 'priority': slang assumes what they
    claim, which EQY's free cut points break. The output keeps the simulation's priority."""
    copies = []
    for source in sources(ibex):
        copy = into / Path(source).relative_to(ibex)
        copy.parent.mkdir(parents=True, exist_ok=True)
        text = Path(source).read_text()
        copy.write_text(re.sub(r"\b(?:unique0?|priority)\s+(?=(?:case|casez|casex|if)\b)", "",
                               text))
        copies.append(str(copy))
    return copies


def sources(ibex: Path) -> list[str]:
    rtl = [f"rtl/{p.name}" for p in sorted((ibex / "rtl").glob("*.sv"))
           if not any(word in p.name for word in SKIPPED)]
    return [str(ibex / name) for name in PACKAGES + rtl + PRIMITIVES]


RUNNING: set[int] = set()  # process groups to kill if this is stopped


def stop(*_: object) -> None:
    for group in list(RUNNING):
        try:
            os.killpg(group, signal.SIGKILL)
        except ProcessLookupError:
            pass
    os._exit(1)


def run(command: list[str], cwd: Path, timeout: int,
        memory: int = 0) -> tuple[int | None, str]:
    """The exit code and output; the code is None if the time ran out. `memory` caps each
    process, in GiB."""
    if memory:
        command = ["prlimit", f"--as={memory << 30}", "--", *command]
    # A session of its own, so that a time limit takes the solvers it started with it.
    with subprocess.Popen(command, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, start_new_session=True) as process:
        RUNNING.add(process.pid)
        try:
            output, _ = process.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
            return None, "timed out"
        finally:
            RUNNING.discard(process.pid)
    return process.returncode, output


def convert(binary: Path, ibex: Path, outdir: Path) -> list[Path]:
    command = [str(binary), "--to", "verilog", "--opt", "array-port=flatten", "-DSYNTHESIS",
               *(f"-I{ibex / name}" for name in INCLUDES), "-o", str(outdir), *sources(ibex)]
    code, output = run(command, outdir.parent, 600)
    if code != 0:
        raise RuntimeError(f"hdlbridge failed:\n{output[-6000:]}")
    return sorted(outdir.glob("*.v"))


def prove(module: str, ibex: Path, outputs: list[Path], work: Path, timeout: int,
          memory: int) -> str:
    """Induction first; what it can't settle goes to EQY. Either proof is a proof."""
    flags = " ".join(["-DSYNTHESIS", *(f"-I{ibex / name}" for name in INCLUDES)])
    work.mkdir(parents=True)
    values = {"module": module, "flags": flags,
              "sources": " ".join(gold_copy(ibex, work / "gold")),
              "outputs": " ".join(str(p) for p in outputs)}
    settings = PARAMETERS.get(module, {})
    values["gold_parameters"] = " ".join(f"-G {k}={v}" for k, v in settings.items())
    values["gate_parameters"] = "".join(f"chparam -set {k} {v} {module}\n"
                                        for k, v in settings.items())
    if problem := elaborate_gate(values, outputs, work, timeout, memory):
        return f"NOTRUN ({problem})"
    (work / "induct.ys").write_text(INDUCTION.format(**values))
    induct_code, _ = run(["yosys", "-q", "-l", "induct.log", "induct.ys"], work, timeout, memory)
    if induct_code == 0:
        return "PROVEN (induction)"
    (work / "equiv.eqy").write_text(EQY.format(**values))
    code, output = run(["eqy", "-f", "-d", "run", "equiv.eqy"], work, timeout, memory)
    if code == 0:
        return "PROVEN (EQY)"
    if code is None:
        return "NOTRUN (time limit)"
    if "Failed to prove equivalence" in output:
        unproven = [line.split()[-1] for line in output.splitlines()
                    if "Failed to prove equivalence of partition" in line]
        return f"UNPROVEN ({len(unproven)} partitions, e.g. {unproven[:3]})"
    errors = [line for line in output.splitlines() if "ERROR" in line or "error:" in line]
    return f"NOTRUN ({errors[0][:160] if errors else output[-160:]})"


def main() -> int:
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("--ibex", type=Path, default=ROOT / "submodules" / "ibex")
    parser.add_argument("--timeout", type=int, default=600, help="seconds for one module")
    parser.add_argument("--memory", type=int, default=3, help="GiB for one solver process")
    parser.add_argument("--jobs", type=int, default=1, help="modules proven at the same time")
    parser.add_argument("--keep", type=Path, help="keep the work directory here")
    parser.add_argument("--set", action="append", default=[], metavar="NAME=VALUE",
                        help="prove the named modules with this parameter value, on both sides")
    parser.add_argument("modules", nargs="*", help="only these modules")
    args = parser.parse_args()
    if args.set and not args.modules:
        parser.error("--set needs the modules it applies to")
    for module in args.modules:
        given = dict(setting.split("=", 1) for setting in args.set)
        PARAMETERS[module] = {**PARAMETERS.get(module, {}), **given}
    for tool in ("eqy", "yosys", "iverilog"):
        if not shutil.which(tool):
            print(f"{tool} is not on PATH", file=sys.stderr)
            return 1
    ibex = args.ibex.resolve()
    if not (ibex / "rtl").is_dir():
        print(f"{ibex}: no Ibex there; run 'git submodule update --init'", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory(prefix="hb_ibex_") as temporary:
        work = (args.keep or Path(temporary)).resolve()
        outdir = work / "out"
        outdir.mkdir(parents=True, exist_ok=True)
        outputs = convert(args.binary.resolve(), ibex, outdir)
        print(f"converted to {len(outputs)} modules", flush=True)
        code, output = run(["iverilog", "-g2005", "-tnull", "-s", TOP,
                            *(str(p) for p in outputs)], work, 600)
        if code != 0:
            print(f"Icarus rejects the output:\n{output[-6000:]}", file=sys.stderr)
            return 1
        print("Icarus elaborates the core", flush=True)
        results: dict[str, str] = {}
        smallest_first = [p.stem for p in sorted(outputs, key=lambda p: p.stat().st_size)]
        chosen = args.modules or smallest_first
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            pending = {pool.submit(prove, module, ibex, outputs, work / module, args.timeout,
                                   args.memory): module for module in chosen}
            for done in as_completed(pending):
                results[pending[done]] = done.result()
                print(f"{pending[done]}: {done.result()}", flush=True)
        status = check_planted(ibex, outputs, work, args.timeout, args.memory)
    proven = sum(1 for result in results.values() if result.startswith("PROVEN"))
    print(f"{proven} of {len(results)} module(s) proven; planted bug {status}")
    return 0 if proven == len(results) and status == "caught" else 1


def check_planted(ibex: Path, outputs: list[Path], work: Path, timeout: int,
                  memory: int) -> str:
    module, old, new = PLANTED
    target = next(p for p in outputs if p.stem == module)
    good = target.read_text()
    bad = good.replace(old, new, 1)
    if bad == good:
        return f"not planted: {module} has no '{old}'"
    target.write_text(bad)
    result = prove(module, ibex, outputs, work / "planted", timeout, memory)
    target.write_text(good)
    return "caught" if result.startswith("UNPROVEN") else f"NOT caught: {result}"


if __name__ == "__main__":
    sys.exit(main())
