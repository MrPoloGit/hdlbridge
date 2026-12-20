# simulate.py - runs a Verilog design in Icarus and its VHDL in GHDL, and compares them.
# SPDX-License-Identifier: Apache-2.0
from __future__ import annotations

import subprocess
from pathlib import Path


def run(command: list[str], cwd: Path, timeout: int = 600) -> str:
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, check=False,
                            timeout=timeout)
    if result.returncode != 0:
        # Icarus's many 'sorry:' notes would push the error out of what is kept.
        lines = (result.stdout + result.stderr).split("\n")
        text = "\n".join(line for line in lines if "sorry:" not in line)
        raise RuntimeError(f"{command[0]} failed:\n{text[-3000:]}")
    return result.stdout


def run_verilog(workdir: Path, sources: list[str]) -> list[str]:
    run(["iverilog", "-g2005-sv", "-o", "tb.vvp", *sources], workdir)
    return run(["vvp", "-n", "tb.vvp"], workdir).split("\n")


def run_vhdl(workdir: Path, sources: list[str], top: str) -> list[str]:
    flags = ["--std=08", "-frelaxed"]
    run(["ghdl", "-a", *flags, *sources], workdir)
    run(["ghdl", "-e", *flags, top], workdir)
    return run(["ghdl", "-r", *flags, top, "--ieee-asserts=disable"], workdir).split("\n")


def first_difference(gold: list[str], gate: list[str]) -> str:
    """The first line that differs, or "". An x from Verilog allows any value."""
    gold = [line.strip().lower() for line in gold if line.startswith("@")]
    gate = [line.strip().lower() for line in gate if line.startswith("@")]
    if not gold:
        return "the Verilog run printed nothing"
    for number, (expected, found) in enumerate(zip(gold, gate)):
        same = len(expected) == len(found) and all(
            e == f or e == "x" for e, f in zip(expected[1:], found[1:]))
        if not same:
            return f"line {number}: Verilog {expected}\n         VHDL    {found}"
    if len(gold) != len(gate):
        return f"{len(gold)} lines from Verilog, {len(gate)} from VHDL"
    return ""
