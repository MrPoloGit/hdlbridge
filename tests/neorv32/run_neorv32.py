#!/usr/bin/env python3
# run_neorv32.py - converts NEORV32's core and tops, elaborates and compares them with the VHDL.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_neorv32.py <hdlbridge> <neorv32-checkout> [--jobs N] [--memory GIB] [--opt K=V] [module ...]

Needs `ghdl` and `yosys` with the ghdl and slang plugins (e.g. oss-cad-suite), and `verilator`
for the simulated checks. Nothing is downloaded. The checkout must be at the pinned commit
f462f142824ee2f31bfaaa174073801bc013a29b of https://github.com/stnolting/neorv32.

Each module gets one verdict:
  PROVEN   equivalent by induction, and a short bounded check agrees
  BOUNDED  no difference within N cycles of reset; NOT a proof
  DIFFERS  a counterexample exists
  SIMULATED  matches the VHDL over a simulated run; NOT a proof (the random generator, whose
             latches can't be synthesized, and the SoC and tops too large to prove)
  NOTRUN   a tool could not run it
The exit status is non-zero for a conversion or elaboration failure, or any DIFFERS.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import resource
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import svtext
import soc_sim
import trng_sim
import wrapper_sim
from generics import ENABLE, GENERICS, TOP_SIZES

# Top-level booleans left off in the "everything enabled" elaboration: each excludes another.
NOT_WITH_THE_REST = {"TRACE_SIMLOG_EN", "OCD_EXT_DTM", "RISCV_ISA_E"}
# 'splitnets' names every bit alike on both sides, however each one holds a vector of registers.
PREPARE = ("prep -flatten; chformal -remove; delete t:$print; memory_collect; memory_map; "
           "async2sync; dffunmap; opt_clean; splitnets")


# The tops around rtl/core: wrappers and FPGA test setups, each with the files it needs.
SETUPS = "test_setups/neorv32_test_setup_"
BRIDGE = "system_integration/xbus2axi4_bridge.vhd"
WRAPPERS = {
    "test_setup_approm": [SETUPS + "approm.vhd"],
    "test_setup_bootloader": [SETUPS + "bootloader.vhd"],
    "test_setup_on_chip_debugger": [SETUPS + "on_chip_debugger.vhd"],
    "xbus2axi4_bridge": [BRIDGE],
    "vivado_ip": [BRIDGE, "system_integration/neorv32_vivado_ip.vhd"],
    "litex_core_complex": ["system_integration/neorv32_litex_core_complex.vhd"],
    "verilog_wrapper": ["verilog/neorv32_verilog_wrapper.vhd"],
}


class Design:
    def __init__(self, checkout: Path, sv: Path, extra: list[str] = []):
        rtl = checkout / "rtl"
        lines = (rtl / "file_list_core.f").read_text().split()
        self.vhdl = [line.replace("$NEORV32_HOME", str(checkout)) for line in lines]
        self.vhdl += [str(rtl / name) for name in extra]
        package = sv / "neorv32_package.sv"
        self.sv = [package] + sorted(f for f in sv.glob("*.sv") if f != package)
        self.package = svtext.read(package)


# The most memory one yosys may map. Without a cap a large proof can exhaust the machine, and the
# kernel then kills whatever is biggest, which need not be one of these.
memory_limit = 4 << 30


def available_memory() -> int:
    found = re.search(r"MemAvailable:\s+(\d+) kB", Path("/proc/meminfo").read_text())
    return int(found[1]) * 1024 if found else 8 << 30


def restrain() -> None:
    resource.setrlimit(resource.RLIMIT_AS, (memory_limit, memory_limit))
    os.nice(10)
    # If memory runs short anyway, have the kernel take this process before anyone else's.
    Path("/proc/self/oom_score_adj").write_text("1000")


def yosys(script: str, work: Path, name: str, limit: int) -> tuple[int | None, str]:
    """Runs one script; a None status means it ran out of time or memory."""
    (work / f"{name}.ys").write_text(script)
    try:
        result = subprocess.run(["yosys", "-s", f"{name}.ys"], cwd=work, capture_output=True,
                                text=True, timeout=limit, check=False, preexec_fn=restrain)
    except subprocess.TimeoutExpired:
        return None, "timeout"
    output = result.stdout + result.stderr
    (work / f"{name}.log").write_text(output)
    exhausted = re.search(r"bad_alloc|out of memory|allocate memory", output, re.I)
    if result.returncode < 0 or (result.returncode and exhausted):
        return None, "out of memory"
    return result.returncode, output


def errors(output: str) -> str:
    return " ".join(re.findall(r"(?:ERROR|error:).*", output)[:2])[:200] or output[-200:]


def vhdl_value(value) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    return value[1] if isinstance(value, tuple) else str(value)


def sv_value(value) -> str:
    if isinstance(value, bool):
        return "1" if value else "0"
    if not isinstance(value, tuple):
        return str(value)
    return f'"{value[1]}"' if value[0] == "text" else f"{len(value[1])}'b{value[1]}"


def enabled(design: Design, top: str) -> dict:
    """Every boolean parameter of `top`, on, except those that exclude each other."""
    text = next((svtext.read(f) for f in design.sv
                 if re.search(rf"^module {top}\b", f.read_text(), re.M)), "")
    header = text[text.find(f"module {top}"):].split("\n) (")[0]
    return {name: True for name in re.findall(r"parameter bit (\w+)", header)
            if name not in NOT_WITH_THE_REST}


def wrapper(design: Design, top: str, ports: dict, params: dict) -> str | None:
    """A module with GHDL's ports (record ports split per field) around the converted one."""
    text = next((svtext.read(f) for f in design.sv
                 if re.search(rf"^module {top}\b", f.read_text(), re.M)), None)
    if text is None:
        return None
    body = text[text.index(f"module {top}"):]
    header = body[:body.index("\n);")] if "\n);" in body else ""
    types, names = {}, {}
    for line in header.split("\n"):
        found = re.match(r"\s*(input|output|inout)\s+(\S+).*?(\w+),?$", line)
        if found:
            types[found[3].lower()], names[found[3].lower()] = found[2], found[3]
    decls, stmts, records, connections = [], [], {}, {}
    for port, info in ports.items():
        width = len(info["bits"])
        span = f"[{width - 1}:0] " if width > 1 else ""
        decls.append(f"    {info['direction']} logic {span}\\{port} ")
        field = re.match(r"(\w+)\[(\w+)\]$", port)
        base = (field[1] if field else port).lower()
        if base not in names:
            raise KeyError(port)
        if field and types[base] not in ("logic", "bit"):
            records[base] = types[base]
            connections[names[base]] = f"s_{base}"
            spelled = re.search(rf"\b({field[2]})\b", design.package, re.I)
            member = f"s_{base}.{spelled[1] if spelled else field[2]}"
            stmts.append(f"    assign {member} = \\{port} ;" if info["direction"] == "input"
                         else f"    assign \\{port}  = {member};")
        else:
            connections[names[base]] = f"\\{port} "
    inst = ",\n".join(f"        .{k}({v})" for k, v in connections.items())
    over = ", ".join(f".{k}({sv_value(v)})" for k, v in params.items())
    locals_ = [f"    neorv32_package::{t} s_{b};" for b, t in records.items()]
    return ("module wrapper (\n" + ",\n".join(decls) + "\n);\n" + "\n".join(locals_ + stmts)
            + f"\n    {top} " + (f"#({over}) " if over else "") + f"dut (\n{inst}\n    );\n"
            + "endmodule\n")


def match_names(work: Path) -> None:
    """Gives the converted module's signals GHDL's names, so that induction can pair them up.

    Drops the wrapper's 'dut.', and spells an unrolled generate's 'x_0_inst.' as 'x[0].inst.'.
    """
    def names(side: str) -> set[str]:
        return set(json.loads((work / f"{side}.json").read_text())["modules"][side]["netnames"])

    def flat(name: str) -> str:
        return re.sub(r"\[(\d+)\]\.", r"_\1_", name)

    gold, gate = names("gold"), names("gate")
    spellings = {flat(n): n for n in gold}
    renames = []
    for name in sorted(gate):
        inner = name.removeprefix("dut.")
        target = spellings.get(flat(inner), inner)
        if target != name and target not in gate:
            renames.append(f"rename \\{name} \\{target}")
    yosys("read_rtlil gate.il\ncd gate\n" + "\n".join(renames) + "\ncd\nwrite_rtlil gate.il\n",
          work, "rename", 300)


def prove(work: Path, both: str, ports: set[str]) -> bool:
    """Induction over signals matched by name. A matched name can stand for different bits on the
    two sides and block it, so failing internal names are unmatched and the proof retried.

    Unmatching only removes a shortcut. Ports are what is compared, so they are never unmatched.
    """
    unmatched: set[str] = set()
    for attempt in range(5):
        (work / "unmatched.txt").write_text("".join(f"{n}\n" for n in sorted(unmatched)))
        rc, out = yosys(both + "equiv_make -blacklist unmatched.txt gold gate eq\n"
                        "hierarchy -top eq\nopt_clean\nequiv_simple -seq 3\nequiv_induct -seq 4\n"
                        "equiv_status -assert\n", work, f"prove{attempt}", 400)
        if rc == 0:
            return True
        names = re.findall(r"Unproven \$equiv \S+ \\(\S+)_gold(?: \[\d+\])? (?:\\(\S+)_gate)?", out)
        failing = {name for pair in names for name in pair if name} - ports - unmatched
        if rc is None or not failing:
            return False
        unmatched |= failing
    return False


def undriven(work: Path, ports: dict) -> list[str]:
    """Outputs the converted module leaves undefined where the VHDL drives them. The proof reads
    an undefined value as 0 ('x' is otherwise outside the comparison, docs/PLAN.md section 8)."""
    gate = json.loads((work / "gate.json").read_text())["modules"]["gate"]["ports"]
    return [name for name, port in ports.items() if port["direction"] == "output"
            and any(g in ("x", "z") and e not in ("x", "z")
                    for e, g in zip(port["bits"], gate[name]["bits"]))]


def compare(design: Design, work: Path, ports: dict) -> tuple[str, str]:
    """Induction over matching signals first; a bounded search if that does not close."""
    both = ("read_rtlil gold.il\ndesign -stash a\nread_rtlil gate.il\ndesign -stash b\n"
            "design -copy-from a -as gold gold\ndesign -copy-from b -as gate gate\n")
    miter = both + ("miter -equiv -flatten -make_assert -make_outputs gold gate miter\n"
                    "hierarchy -top miter\nopt_clean\n")
    outputs = [b for p in ports.values() if p["direction"] == "output" for b in p["bits"]]
    constant = sum(1 for b in outputs if isinstance(b, str))
    share = f"{constant} of {len(outputs)} output bits are constant" if constant else ""

    def bounded(depth: int) -> tuple[str, str]:
        rc, out = yosys(miter + f"sat -verify -prove-asserts -seq {depth} -set-init-zero "
                        "-show-ports miter\n", work, f"bmc{depth}", 300)
        if rc == 0:
            return "same", ""
        if rc is None:
            return "timeout", ""
        if "model found" in out:
            return "differs", f"{depth} cycles, see {work}/bmc{depth}.log"
        return "failed", "sat: " + errors(out)

    if prove(work, both, set(ports)):
        result, note = bounded(4)  # a proof a bounded check contradicts is no proof
        if result == "differs":
            return "DIFFERS", "(induction passed) " + note
        cross = "" if result == "same" else "no bounded cross-check"
        return "PROVEN", "; ".join(x for x in (share, cross) if x)
    for depth in (12, 4):
        result, note = bounded(depth)
        if result == "same":
            return "BOUNDED", "; ".join(x for x in (f"{depth} cycles", share) if x)
        if result == "differs":
            return "DIFFERS", note
        if result == "failed":
            return "NOTRUN", note
    return "NOTRUN", "the solver ran out of time or memory"


def verify(design: Design, scratch: Path, name: str) -> tuple[str, str, str]:
    """Compares one module. Its files are kept only if there is something to look into: they are
    large, and /tmp is often held in memory."""
    work = Path(tempfile.mkdtemp(prefix=name + "_", dir=scratch))
    verdict, note = check(design, work, name)
    if verdict in ("PROVEN", "BOUNDED", "SIMULATED"):
        shutil.rmtree(work)
    return name, verdict, note


def check(design: Design, work: Path, name: str) -> tuple[str, str]:
    module = name.split("@")[0]
    top = module if module.startswith(("neoTRNG", "xbus2")) else "neorv32_" + module
    params = dict(GENERICS.get(name, {}))
    if params.pop(ENABLE, False):
        params = {**enabled(design, top), **params}
    flags = " ".join(f"-g{k}={vhdl_value(v)}" for k, v in params.items())
    rc, out = yosys(f"plugin -i ghdl\nghdl --std=08 -frelaxed --latches --work=neorv32 {flags} "
                    f"{' '.join(design.vhdl)} -e {top}\n{PREPARE}\nrename -top gold\n"
                    "write_json gold.json\nwrite_rtlil gold.il\n", work, "gold", 600)
    if rc != 0:
        return "NOTRUN", "gold: " + errors(out)
    ports = json.loads((work / "gold.json").read_text())["modules"]["gold"]["ports"]
    try:
        text = wrapper(design, top, ports, params)
    except KeyError as missing:
        return "DIFFERS", f"port {missing} is missing from the output"
    if text is None:
        return "NOTRUN", "no converted module"
    (work / "wrapper.sv").write_text(text)
    files = " ".join(str(f) for f in design.sv)
    rc, out = yosys(f"plugin -i slang\nread_slang {files} wrapper.sv --top wrapper\n{PREPARE}\n"
                    "rename -top gate\nwrite_json gate.json\nwrite_rtlil gate.il\n",
                    work, "gate", 600)
    if rc != 0:
        return "NOTRUN", "gate: " + errors(out)
    if missing := undriven(work, ports):
        return "DIFFERS", "left undriven: " + ", ".join(missing[:4])
    match_names(work)
    return compare(design, work, ports)


def elaborate(design: Design, work: Path, label: str, extra: str) -> bool:
    files = " ".join(str(f) for f in design.sv)
    rc, out = yosys(f"plugin -i slang\nread_slang {files} --top neorv32_top {extra}\n",
                    work, f"elab_{label}", 900)
    print(f"elaborate neorv32_top, {label}: " + ("ok" if rc == 0 else "FAILED " + errors(out)))
    return rc == 0


# Faults planted in the converted output (docs/PLAN.md section 8): each must come out DIFFERS,
# or a PROVEN means nothing. (module, pattern, replacement)
FAULTS = [
    ("wdt", r"assign bus_rsp_o\.err = 1'b0;", ""),             # an output left undriven
    ("sysinfo", r"assign bus_rsp_o\.ack = .*?;", ""),          # an undriven record field
    ("gptmr_slice", r"== 1'b1", "== 1'b0"),                    # wrong logic
    ("cpu_regfile", r"(regfile\[addr\[[^\]]*\]\] <= )rd_data_i;", r"\1~rd_data_i;"),  # memory
]


def convert(binary: Path, sources: list[str], out: Path, options: list[str] = []) -> bool:
    flags = [word for option in options for word in ("--opt", option)]
    converted = subprocess.run([str(binary.resolve()), "--to", "sv", *flags, *sources,
                                "-o", str(out)], capture_output=True, text=True, check=False)
    if converted.returncode != 0:
        print(converted.stdout + converted.stderr)
    return converted.returncode == 0


def self_test(checkout: Path, sv: Path, scratch: Path) -> bool:
    caught = True
    for module, pattern, replacement in FAULTS:
        work = Path(tempfile.mkdtemp(prefix="fault_", dir=scratch))
        shutil.copytree(sv, work / "sv")
        path = work / "sv" / f"neorv32_{module}.sv"
        changed, count = re.subn(pattern, replacement, svtext.read(path), count=1)
        path.write_text(changed)
        _, verdict, note = verify(Design(checkout, work / "sv"), work, module) if count \
            else (module, "no match", "")
        if "missing from the output" in note:
            verdict = f"BROKEN CHECK ({note})"  # a difference, but not the planted one
        shutil.rmtree(work)
        print(f"planted fault in {module}: {verdict}")
        caught = caught and verdict == "DIFFERS"
    return caught


def simulate(bench, binary: Path, checkout: Path, scratch: Path, *top) -> tuple[str, str]:
    """For what the formal tools can't take: the same stimulus on both sides."""
    work = Path(tempfile.mkdtemp(prefix="sim_", dir=scratch))
    verdict, note = bench.compare(binary.resolve(), checkout, work, *top)
    if verdict == "SIMULATED":
        shutil.rmtree(work)
    return verdict, note


def main() -> int:
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("modules", nargs="*")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--memory", type=float, help="cap per job in GiB (default: from free)")
    parser.add_argument("--opt", action="append", default=[], help="passed to hdlbridge")
    args = parser.parse_args()

    global memory_limit
    share = available_memory() * 8 // 10 // args.jobs
    memory_limit = int(args.memory * (1 << 30)) if args.memory else max(share, 2 << 30)

    scratch = Path(tempfile.mkdtemp(prefix="hb_neorv32_"))
    checkout = args.checkout.resolve()
    sources = sorted(str(f) for f in (checkout / "rtl" / "core").glob("*.vhd"))
    if not convert(args.binary, sources, scratch / "sv", args.opt):
        return 1
    print(f"converted {len(sources)} files; work directory: {scratch}")
    design = Design(checkout, scratch / "sv")
    # The planted faults are written against the default output.
    plain = scratch / ("sv_plain" if args.opt else "sv")
    if args.opt and not convert(args.binary, sources, plain):
        return 1
    if not self_test(checkout, plain, scratch):
        print("the check misses a planted fault, so its verdicts can't be trusted")
        return 1

    everything = {**enabled(design, "neorv32_top"), **TOP_SIZES}
    ok = elaborate(design, scratch, "defaults", "")
    flags = " ".join(f"-G {k}={sv_value(v)}" for k, v in everything.items())
    ok = elaborate(design, scratch, "everything_enabled", flags) and ok

    every = [f.stem.removeprefix("neorv32_") for f in design.sv[1:]]
    every += [name for name in GENERICS if "@" in name and name.split("@")[0] not in WRAPPERS]
    every += [name for name in WRAPPERS] + [n for n in GENERICS
                                            if "@" in n and n.split("@")[0] in WRAPPERS]
    # Each wrapper is converted with the core on its own: its generics must not shape the others'.
    designs = {}
    for name, extra in WRAPPERS.items():
        out = scratch / f"sv_{name}"
        added = [str(checkout / "rtl" / f) for f in extra]
        if not convert(args.binary, sources + added, out, args.opt):
            return 1
        designs[name] = Design(checkout, out, extra)
    print(f"converted {len(WRAPPERS)} wrappers and test setups with the core")
    verdicts: dict[str, int] = {}
    simulated: tuple[str, str] | None = None
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for name, verdict, note in pool.map(
                lambda n: verify(designs.get(n.split("@")[0], design), scratch, n),
                args.modules or every):
            if args.opt:
                pass  # the simulations convert without options, so they would prove nothing
            elif verdict == "NOTRUN" and name in trng_sim.MODULES:
                if simulated is None:
                    simulated = simulate(trng_sim, args.binary, checkout, scratch)
                verdict, note = simulated
            elif verdict == "NOTRUN" and name == "top@full":
                verdict, note = simulate(soc_sim, args.binary, checkout, scratch)
            elif verdict in ("NOTRUN", "BOUNDED") and (base := name.split("@")[0]) in WRAPPERS \
                    and base != "xbus2axi4_bridge":
                run_note = simulate(wrapper_sim, args.binary, checkout, scratch, WRAPPERS[base],
                                    "neorv32_" + base, dict(GENERICS.get(name, {})))
                if verdict == "NOTRUN" or run_note[0] == "DIFFERS":
                    verdict, note = run_note
                else:
                    note += f"; also {run_note[0]}: {run_note[1]}"
            verdicts[verdict] = verdicts.get(verdict, 0) + 1
            print(f"{verdict:8} {name} {note}", flush=True)
    print(", ".join(f"{count} {verdict}" for verdict, count in sorted(verdicts.items())))
    return 0 if ok and "DIFFERS" not in verdicts else 1


if __name__ == "__main__":
    sys.exit(main())
