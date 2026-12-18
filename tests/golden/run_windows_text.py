#!/usr/bin/env python3
# run_windows_text.py - Windows line endings, byte-order marks and file names.
# SPDX-License-Identifier: Apache-2.0
"""usage: run_windows_text.py <hdlbridge>
Every test design must convert the same as Windows editors may save it, and a file named outside
any one Windows code page must convert too. Needs no EDA tools."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Callable, Iterator
from pathlib import Path

TESTS = Path(__file__).resolve().parent.parent
SOURCES = {".v", ".sv", ".vh", ".svh", ".vhd", ".vhdl", ".hex", ".mem", ".f", ".hbc"}
MARK = b"\xef\xbb\xbf"
# (directory, input files, output languages)
EQUIVALENCE = (("cases", "design*.vhd", ("sv", "verilog")),
               ("cases_v", "design*.v", ("sv", "verilog", "vhdl")),
               ("cases_sv", "design*.sv", ("verilog", "vhdl")))
VARIANTS: dict[str, Callable[[bytes], bytes]] = {
    "CRLF": lambda data: data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"),
    "byte-order mark": lambda data: data if data.startswith(MARK) else MARK + data,
}


def runs() -> Iterator[tuple[str, Path, list[str]]]:
    """(name, case directory, arguments) of every conversion."""
    for case in sorted(p for p in (TESTS / "golden/cases").iterdir() if p.is_dir()):
        args_file = case / "args.txt"
        args = args_file.read_text(encoding="utf-8").split() if args_file.exists() else []
        yield f"golden/{case.name}", case, args
    for group, pattern, targets in EQUIVALENCE:
        for case in sorted(p for p in (TESTS / "equiv" / group).iterdir() if p.is_dir()):
            options = case / "options"
            extra = options.read_text(encoding="utf-8").split() if options.exists() else []
            files = sorted(p.name for p in case.glob(pattern))
            for to in targets:
                yield f"{group}/{case.name} to {to}", case, ["--to", to, *extra, *files,
                                                             "-o", "converted"]


def convert(binary: Path, case: Path, args: list[str], work: Path,
            rewrite: Callable[[bytes], bytes]) -> tuple[int, bytes, bytes, dict[str, bytes]]:
    shutil.copytree(case, work)
    for path in work.rglob("*"):
        if path.is_file() and path.suffix.lower() in SOURCES:
            path.write_bytes(rewrite(path.read_bytes()))
    before = set(work.rglob("*"))
    result = subprocess.run([str(binary), *args], cwd=work, capture_output=True, check=False)
    written = {p.relative_to(work).as_posix(): p.read_bytes()
               for p in work.rglob("*") if p.is_file() and p not in before}
    return result.returncode, result.stdout, result.stderr, written


def unicode_names(binary: Path, work: Path) -> list[str]:
    """A directory and file named in Cyrillic and Greek, converted and reported."""
    source = work / "\u043f\u0440\u043e\u0435\u043a\u0442" / "\u03c3\u03c7\u03ad\u03b4\u03b9\u03bf.v"
    source.parent.mkdir()
    source.write_text("module named(input wire a, output wire y);\n  assign y = a;\nendmodule\n",
                      encoding="utf-8")
    args = ["--to", "sv", str(source), "-o", str(source.parent), "--report", str(work / "r.json")]
    result = subprocess.run([str(binary), *args], capture_output=True, check=False)
    if result.returncode != 0:
        return [f"non-ASCII file name: {result.stderr.decode(errors='replace')}"]
    if not (source.parent / "named.sv").exists():
        return ["non-ASCII file name: the output is not where it was asked for"]
    report = json.loads((work / "r.json").read_text(encoding="utf-8"))
    if Path(report["inputs"][0]) != source:
        return [f"non-ASCII file name: the report names {report['inputs'][0]!r}"]
    return []


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    binary = parser.parse_args().binary.resolve()

    errors = []
    count = 0
    for name, case, args in runs():
        count += 1
        with tempfile.TemporaryDirectory(prefix="hb_text_") as tmp:
            plain = convert(binary, case, args, Path(tmp) / "plain", lambda data: data)
            for number, (variant, rewrite) in enumerate(VARIANTS.items()):
                if convert(binary, case, args, Path(tmp) / str(number), rewrite) != plain:
                    errors.append(f"{name}: differs with {variant}")

    with tempfile.TemporaryDirectory(prefix="hb_text_") as tmp:
        errors += unicode_names(binary, Path(tmp))

    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"{count} conversions are the same with CRLF and with a byte-order mark")
    return 0


if __name__ == "__main__":
    sys.exit(main())
