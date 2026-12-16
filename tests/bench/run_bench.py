#!/usr/bin/env python3
# run_bench.py - how fast hdlbridge converts a large VHDL design.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_bench.py <hdlbridge> <neorv32 checkout> [--copies N] [--runs N]
Times N renamed copies of NEORV32's core (24,000 lines each) to SV and Verilog; use a release
build. docs/PLAN.md's goal is 100,000 lines in a second: this measures it, it does not gate."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def prepare(checkout: Path, copies: int, work: Path) -> tuple[list[str], int]:
    """Writes `copies` copies of the core, every NEORV32 name prefixed apart, and counts lines."""
    listed = (checkout / "rtl" / "file_list_core.f").read_text().split()
    files: list[str] = []
    lines = 0
    for copy in range(copies):
        folder = work / f"copy{copy}"
        folder.mkdir()
        for number, entry in enumerate(listed):
            text = Path(entry.replace("$NEORV32_HOME", str(checkout))).read_text(errors="replace")
            text = re.sub(r"\bneorv32_", f"nv{copy}_", text, flags=re.I)
            path = folder / f"{number:03d}.vhd"
            path.write_text(text)
            files.append(str(path))
            lines += text.count("\n")
    return files, lines


def best_time(binary: Path, target: str, files: list[str], out: Path, runs: int) -> float:
    best = float("inf")
    for _ in range(runs):
        started = time.perf_counter()
        result = subprocess.run([str(binary), "--to", target, "--opt", "assert=drop", *files,
                                 "-o", str(out)], capture_output=True, text=True, check=False)
        elapsed = time.perf_counter() - started
        if result.returncode != 0:
            print(result.stderr[-2000:], file=sys.stderr)
            raise SystemExit(f"hdlbridge --to {target} failed")
        best = min(best, elapsed)
    return best


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--copies", type=int, default=4)
    parser.add_argument("--runs", type=int, default=3)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="hb_bench_") as tmp:
        work = Path(tmp)
        files, lines = prepare(args.checkout, args.copies, work)
        print(f"{lines} lines of VHDL in {len(files)} files")
        for target in ("sv", "verilog"):
            out = work / f"out_{target}"
            out.mkdir()
            seconds = best_time(args.binary.resolve(), target, files, out, args.runs)
            print(f"--to {target:8} {seconds:6.2f} s  {lines / seconds:9.0f} lines/s  "
                  f"({100000 / (lines / seconds):.2f} s per 100,000 lines)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
