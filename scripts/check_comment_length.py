#!/usr/bin/env python3
"""Checks STYLE.md's 3-line cap on comments and Python docstrings. Test inputs, golden outputs
and third-party designs are exempt. Line-based heuristics, good enough for a style check."""
from __future__ import annotations

import ast
import sys
from collections.abc import Iterator
from pathlib import Path

# Directories exempt per STYLE.md: test inputs, golden outputs and third-party designs.
EXEMPT_DIR_PARTS: set[tuple[str, ...]] = {
    ("tests", "snippets"),
    ("tests", "golden", "cases"),
    ("tests", "corpus"),
    ("tests", "vhdl", "corpus"),
    ("tests", "equiv", "cases"),
    ("submodules",),
}

SLASH_COMMENT_EXTS = {".cpp", ".hpp", ".h", ".cc"}
HASH_COMMENT_EXTS = {".py", ".cmake", ".yml", ".yaml"}
HASH_COMMENT_NAMES = {"Makefile", ".clang-tidy", ".editorconfig", ".clang-format"}
SKIP_DIRS = {".git", "build", ".claude"}


def find_repo_root(start: Path) -> Path:
    p = start
    for _ in range(6):
        if (p / ".git").exists():
            return p
        p = p.parent
    raise SystemExit("could not find repo root")


def is_exempt(rel: Path) -> bool:
    parts = rel.parts
    return any(parts[: len(prefix)] == prefix for prefix in EXEMPT_DIR_PARTS)


def iter_target_files(root: Path) -> Iterator[tuple[Path, str]]:
    for p in root.rglob("*"):
        if p.is_dir() or "docs" in p.parts:
            continue
        if any(part in SKIP_DIRS or part.startswith("build-") for part in p.parts):
            continue
        rel = p.relative_to(root)
        if is_exempt(rel):
            continue
        if p.suffix in SLASH_COMMENT_EXTS:
            yield p, "slash"
        elif p.suffix in HASH_COMMENT_EXTS or p.name in HASH_COMMENT_NAMES:
            yield p, "hash"
        elif p.name == "CMakeLists.txt":
            yield p, "hash"


def check_hash_file(path: Path) -> list[tuple[int, int]]:
    violations: list[tuple[int, int]] = []
    lines = path.read_text(errors="replace").splitlines()
    run_start = 0
    run_len = 0
    for i, line in enumerate(lines):
        stripped = line.strip()
        is_comment = stripped.startswith("#") and not (i == 0 and stripped.startswith("#!"))
        if is_comment:
            if run_len == 0:
                run_start = i + 1
            run_len += 1
            continue
        if run_len > 3:
            violations.append((run_start, run_len))
        run_len = 0
    if run_len > 3:
        violations.append((run_start, run_len))
    return violations


def check_slash_file(path: Path) -> list[tuple[int, int]]:
    violations: list[tuple[int, int]] = []
    lines = path.read_text(errors="replace").splitlines()
    run_start = 0
    run_len = 0
    i = 0
    n = len(lines)
    while i < n:
        stripped = lines[i].strip()
        if stripped.startswith("//"):
            if run_len == 0:
                run_start = i + 1
            run_len += 1
            i += 1
            continue
        if stripped.startswith("/*"):
            # A block comment's own line span, inclusive of its closing line
            # even when code follows '*/' on it.
            block_len = 1
            j = i
            if "*/" not in lines[j][lines[j].index("/*") + 2 :]:
                j += 1
                while j < n and "*/" not in lines[j]:
                    block_len += 1
                    j += 1
                if j < n:
                    block_len += 1
            if run_len == 0:
                run_start = i + 1
            run_len += block_len
            i = j + 1
            continue
        if run_len > 3:
            violations.append((run_start, run_len))
        run_len = 0
        i += 1
    if run_len > 3:
        violations.append((run_start, run_len))
    return violations


def check_docstrings(path: Path) -> list[tuple[int, int]]:
    violations: list[tuple[int, int]] = []
    for node in ast.walk(ast.parse(path.read_text(errors="replace"))):
        if not isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)):
            continue
        if ast.get_docstring(node, clean=False) is None:
            continue
        first = node.body[0]
        length = first.end_lineno - first.lineno + 1
        if length > 3:
            violations.append((first.lineno, length))
    return violations


def main() -> int:
    root = find_repo_root(Path.cwd())
    total = 0
    checked = 0
    for path, kind in sorted(iter_target_files(root)):
        checked += 1
        violations = check_hash_file(path) if kind == "hash" else check_slash_file(path)
        if path.suffix == ".py":
            violations += check_docstrings(path)
        for start, length in violations:
            total += 1
            print(f"{path.relative_to(root)}:{start}: comment block is {length} lines (max 3)")
    print(f"\nChecked {checked} files, {total} violation(s).", file=sys.stderr)
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
