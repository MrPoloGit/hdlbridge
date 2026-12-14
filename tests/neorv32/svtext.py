# svtext.py - reads converted SystemVerilog without its comments, for tools that parse it.
# SPDX-License-Identifier: Apache-2.0
import re
from pathlib import Path


def read(path: Path) -> str:
    """The file's code; '//' inside a string literal is kept."""
    return re.sub(r'("(?:\\.|[^"\\\n])*")|[ \t]*//[^\n]*', lambda m: m[1] or "",
                  path.read_text())
