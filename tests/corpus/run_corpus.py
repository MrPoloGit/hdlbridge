#!/usr/bin/env python3
# run_corpus.py - corpus statistics for the hdlbridge binary.
# SPDX-License-Identifier: Apache-2.0
"""Runs hdlbridge over a corpus of real VHDL files and prints pass/fail
and diagnostic-code statistics. Informational, not a pass/fail gate:
the corpus deliberately includes a malformed file (bad.vhd)."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

CODE_RE = re.compile(r"\[(\w+)\]")


def run_one(binary: Path, vhd_file: Path, out_dir: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(binary), "--to", "sv", "-o", str(out_dir), str(vhd_file)],
        capture_output=True,
        text=True,
        check=False,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument(
        "--corpus-dir", type=Path, default=Path(__file__).parent.parent / "vhdl" / "corpus"
    )
    args = parser.parse_args()

    binary = args.binary.resolve()
    files = sorted(args.corpus_dir.glob("*.vhd"))
    if not files:
        print(f"no .vhd files found under {args.corpus_dir}", file=sys.stderr)
        return 1

    converted: list[str] = []
    failed: list[str] = []
    codes: Counter[str] = Counter()
    total_lines = 0

    with tempfile.TemporaryDirectory() as tmp:
        out_dir = Path(tmp)
        for vhd_file in files:
            total_lines += len(vhd_file.read_text().splitlines())
            result = run_one(binary, vhd_file, out_dir)
            if result.returncode == 0:
                converted.append(vhd_file.name)
            else:
                failed.append(vhd_file.name)
            codes.update(CODE_RE.findall(result.stdout))
            codes.update(CODE_RE.findall(result.stderr))

    print(f"corpus: {len(files)} file(s), {total_lines} line(s) total")
    print(f"  converted: {len(converted)}")
    print(f"  failed:    {len(failed)}" + (f" ({', '.join(failed)})" if failed else ""))
    if codes:
        print("diagnostic codes seen:")
        for code, count in codes.most_common():
            print(f"  {code}: {count}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
