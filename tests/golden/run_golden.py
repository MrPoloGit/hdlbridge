#!/usr/bin/env python3
# run_golden.py - run golden tests against the hdlbridge binary.
# SPDX-License-Identifier: Apache-2.0
"""Runs each case directory under tests/golden/cases against the hdlbridge
binary and compares its output to the checked-in golden files."""

from __future__ import annotations

import argparse
import difflib
import subprocess
import sys
from pathlib import Path


def load_args(case_dir: Path) -> list[str]:
    args_file = case_dir / "args.txt"
    if not args_file.exists():
        return []
    return args_file.read_text().split()


def check_stream(case_dir: Path, name: str, actual: str, update: bool) -> list[str]:
    golden_path = case_dir / f"{name}.golden"
    if update:
        golden_path.write_text(actual)
        return []
    expected = golden_path.read_text() if golden_path.exists() else ""
    if actual == expected:
        return []
    diff = "\n".join(
        difflib.unified_diff(
            expected.splitlines(),
            actual.splitlines(),
            fromfile=f"{golden_path} (expected)",
            tofile=f"{name} (actual)",
            lineterm="",
        )
    )
    return [f"{case_dir.name}/{name} mismatch:\n{diff}"]


def check_exit_code(case_dir: Path, actual_code: int, update: bool) -> list[str]:
    golden_path = case_dir / "exit_code.golden"
    if update:
        golden_path.write_text(f"{actual_code}\n")
        return []
    expected_code = int(golden_path.read_text().strip()) if golden_path.exists() else 0
    if actual_code == expected_code:
        return []
    return [f"{case_dir.name}: exit code {actual_code}, expected {expected_code}"]


def sources_of(case_dir: Path) -> set[str]:
    """The HDL files the case's arguments name: its inputs, never taken for generated ones."""
    return {arg for arg in load_args(case_dir) if (case_dir / arg).is_file()}


def check_generated_outputs(case_dir: Path, update: bool) -> list[str]:
    """For every '<name>.sv.golden', '.v.golden' or '.vhd.golden' in the case, diffs the file the
    run just wrote and removes it -- a generated file is never checked in. In --update mode every
    such file the run wrote gets a golden instead, so a new case's first run is its baseline."""
    errors: list[str] = []
    suffixes = (".sv", ".v", ".vhd")
    written = {p.name for suffix in suffixes for p in case_dir.glob("*" + suffix)}
    written -= sources_of(case_dir)
    goldens = {
        p.name.removesuffix(".golden")
        for suffix in suffixes
        for p in case_dir.glob(f"*{suffix}.golden")
    }
    for name in sorted(written):
        path = case_dir / name
        if not update and name not in goldens:
            errors.append(f"{case_dir.name}: unexpected generated file {name}")
            path.unlink()
            continue
        errors += check_stream(case_dir, name, path.read_text(), update)
        path.unlink()
    if not update:
        for name in sorted(goldens - written):
            errors.append(f"{case_dir.name}: expected generated file {name} was not written")
    return errors


def run_case(binary: Path, case_dir: Path, update: bool) -> list[str]:
    result = subprocess.run(
        [str(binary), *load_args(case_dir)],
        cwd=case_dir,
        capture_output=True,
        text=True,
        check=False,
    )
    errors = check_stream(case_dir, "stdout", result.stdout, update)
    errors += check_stream(case_dir, "stderr", result.stderr, update)
    errors += check_exit_code(case_dir, result.returncode, update)
    errors += check_generated_outputs(case_dir, update)
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="path to the hdlbridge binary")
    parser.add_argument("--cases-dir", type=Path, default=Path(__file__).parent / "cases")
    parser.add_argument(
        "--update", action="store_true", help="write golden files instead of checking them"
    )
    args = parser.parse_args()

    case_dirs = sorted(p for p in args.cases_dir.iterdir() if p.is_dir())
    if not case_dirs:
        print(f"no golden cases found under {args.cases_dir}", file=sys.stderr)
        return 1

    binary = args.binary.resolve()
    all_errors: list[str] = []
    for case_dir in case_dirs:
        all_errors.extend(run_case(binary, case_dir, args.update))

    if all_errors:
        for error in all_errors:
            print(error, file=sys.stderr)
        print(f"{len(all_errors)} golden check(s) failed", file=sys.stderr)
        return 1

    print(f"{len(case_dirs)} golden case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
