# Contributing to hdlbridge

The one rule everything else serves: **never translate silently wrong.** A construct that can't
be converted faithfully is an error, or a warning that says what was lost, with file and line.
A clear refusal is a better change than output that is usually right.

## Reporting a bug

Include the smallest source that shows it, the full command, `hdlbridge --version`, what you
got and what you expected. Output that behaves differently from its source is the most serious
kind: say how you saw it (simulator, synthesis tool or proof). Only send code you're allowed to
publish.

## Setting up

Building needs what the [README](README.md#building) lists. On Linux the `Makefile` wraps it:

```sh
make build      # configure and build; uses Ninja
make test       # build and run the tests
```

Without Ninja, add `GENERATOR="Unix Makefiles"`. On macOS and Windows use the `cmake` and
`ctest` commands in the README.

| For | You also need |
|---|---|
| Formatting and lint | `clang-format` and `clang-tidy`, version 18 |
| Tests | Python 3.10 or newer |
| `make equiv`, `make sim` | [oss-cad-suite](https://github.com/YosysHQ/oss-cad-suite-build) on `PATH` |
| `make neorv32`, `picorv32`, `ibex` | oss-cad-suite; the cores are fetched as submodules |

## Before a pull request

```sh
make format-check                          # CI runs this; `make format` fixes it
python3 scripts/check_comment_length.py    # CI runs this
make test                                  # CI runs this
make lint                                  # should report no warnings
```

CI builds with warnings as errors using GCC 13 and Clang 18 on Linux, Apple Clang on macOS and
MSVC on Windows.

If your change affects what gets written, also run `make equiv` and `make sim`. Both are slow,
and `make test` doesn't include them.

## Changing what gets written

- **Prove it.** Add an equivalence case. Each one plants a bug in the output that the proof must
  catch, since a proof that can't fail shows nothing.
- **Simulate what a proof can't see,** such as evaluation order, delta cycles or message text.
  A bounded check or a simulation is not a proof; don't describe it as one.
- **Compare the output you didn't mean to change.** After touching shared code, convert the
  existing cases before and after: other outputs should be byte-identical.
- **Keep defaults.** A new `--opt` or `--style` value shouldn't change output when it isn't
  given.

## Adding tests

A fix comes with a test that failed before it.

| Test | Where | Use it for |
|---|---|---|
| Unit | `tests/{common,vhdl,verilog,emit,driver}/test_*.cpp` | One behaviour, with `HB_TEST` |
| Golden | `tests/golden/cases/<name>/` | Exact output, messages and exit code |
| Equivalence, VHDL input | `tests/equiv/cases/<name>/` | `design.vhd`, `gold.vhd`, often `bug.txt` |
| Equivalence, Verilog and SV input | `tests/equiv/cases_v/`, `cases_sv/` | `design.v` or `.sv`, `bug.txt`, `bug_v.txt` |
| Simulation | `tests/sim/` | A source against its converted output, in both directions |

The top module or entity of an equivalence case is named after its directory. `gold.vhd` is
`design.vhd` plus anything only GHDL needs; keep their logic the same. A planted bug is two
lines: text to find in the output, and its replacement. For VHDL input it's `bug.txt`, with
`bug_v.txt` for Verilog output where that text differs; without one, the first reset comparison
is inverted. The VHDL cases are also simulated against their Verilog output, where a
`starts_unknown` file names outputs allowed to be `x` until first set. For Verilog and SV input, `bug.txt` is
for VHDL output and `bug_v.txt` for SV and Verilog output.

A golden case has `args.txt`, its input files and `*.golden` files. To write the latter:

```sh
python3 tests/golden/run_golden.py --update build/src/driver/hdlbridge
git diff tests/golden          # read every change before keeping it
```

To run some of the Verilog equivalence cases:

```sh
python3 tests/equiv/run_equiv_v.py build/src/driver/hdlbridge --to sv literals operators
```

## Where things are

| Directory | Holds |
|---|---|
| `src/common` | Diagnostics, arena, text and platform code |
| `src/vhdl`, `src/verilog` | Front ends: source to the intermediate representation (IR) |
| `src/ir` | The IR, and rewrites on it |
| `src/emit` | IR to SystemVerilog, Verilog and VHDL text |
| `src/driver` | Command line, options and files |

Dependencies go one way: `driver` uses `emit` and the front ends, which use `ir`, which uses
`common`.

## Code style

For every file: UTF-8, LF line ends, a final newline and no trailing spaces (`.editorconfig` and
`.gitattributes`), and lines of up to 100 columns. A file that breaks one of these on purpose, to
test it, stays as it is. Where a rule below doesn't cover something, do as the files around it do.

### C++

`.clang-format` and `.clang-tidy` settle layout and most checks. Beyond them:

- C++20 and the standard library only; a new dependency needs a written reason.
- 4 spaces. `snake_case` for files, types, functions and variables; `trailing_` for private
  members; `UPPER_SNAKE_CASE` for enum values and constants; namespaces `hb::<module>`.
- Every source file starts with `// file.cpp - purpose.` and
  `// SPDX-License-Identifier: Apache-2.0`.
- Comments explain why, in at most 3 lines.
- Aim for under 800 lines a file and 60 a function.
- The arena owns AST and IR nodes; otherwise `std::unique_ptr`, never raw `new` or `delete`.
- Problems in the user's input are diagnostics, not exceptions. Only `main()` exits, and library
  code doesn't print.
- Output must be deterministic: no ordering by pointers or unordered containers, no timestamps.
- A message says what happened and what to do, and names the option that changes it.

### Test designs in HDL

These apply to Verilog, SystemVerilog and VHDL written for tests. A file covers one behaviour,
is named for it and starts with a comment saying what it covers. Spaces, never tabs.

A design may break any rule here when that is what it tests. Don't reformat existing test
inputs: expected messages and golden files record their line and column numbers. Third-party
designs keep their own style.

**Verilog** (`.v`, `.vh`)

- 4 spaces.
- `snake_case` names, one module port to a line, ANSI port lists.
- `<=` in clocked blocks, `=` in combinational ones, and `always @*` for the latter.
- Connect instances by name.

```verilog
// A register with an enable.
module enable_register #(
    parameter W = 8
) (
    input  wire         clk,
    input  wire         en,
    input  wire [W-1:0] d,
    output reg  [W-1:0] q
);
    always @(posedge clk) begin
        if (en) begin
            q <= d;
        end
    end
endmodule
```

**SystemVerilog** (`.sv`, `.svh`)

- 2 spaces.
- `logic`, `always_ff`, `always_comb` and `always_latch`; typed parameters.
- As in Verilog for ports, assignments and instances. The lowRISC style is fine too: `_i`, `_o`
  and `_q` suffixes and `CamelCase` parameters.

```systemverilog
// A register with an enable.
module enable_register #(
    parameter int unsigned Width = 8
) (
    input  logic             clk_i,
    input  logic             en_i,
    input  logic [Width-1:0] d_i,
    output logic [Width-1:0] q_o
);
  always_ff @(posedge clk_i) begin
    if (en_i) begin
      q_o <= d_i;
    end
  end
endmodule
```

**VHDL** (`.vhd`, `.vhdl`)

- 4 spaces; the one-construct files in `tests/snippets/` use 2.
- Lowercase keywords and `snake_case` names, one port or signal to a line.
- `ieee.numeric_std` for arithmetic; connect instances by name.

```vhdl
-- A register with an enable.
library ieee;
use ieee.std_logic_1164.all;

entity enable_register is
    generic (
        W : positive := 8
    );
    port (
        clk : in  std_logic;
        en  : in  std_logic;
        d   : in  std_logic_vector(W - 1 downto 0);
        q   : out std_logic_vector(W - 1 downto 0)
    );
end entity;

architecture rtl of enable_register is
begin
    process (clk) begin
        if rising_edge(clk) then
            if en = '1' then
                q <= d;
            end if;
        end if;
    end process;
end architecture;
```

### HDL that hdlbridge writes

By default all three languages come out with 4 spaces, one port to a line, lowercase keywords
and a header naming the source file, with no timestamp. Other layouts go behind a `--style` key.

### YAML (`.yml`, `.yaml`)

For the GitHub workflows:

- 2 spaces; new files end in `.yml`.
- `kebab-case` job names, and a blank line between named steps.
- Pin versions: actions (`actions/checkout@v4.2.2`), runners (`ubuntu-24.04`, not `latest`)
  and tools (`clang-format-18`).
- `permissions: contents: read` at the top; give a job more only where it needs it.
- Comments of at most 3 lines.

### Everything else

| Files | Style |
|---|---|
| CMake | 4 spaces, `target_*` commands, `snake_case` targets, source files listed in order, one to a line. Works with CMake 3.19 |
| Makefile | A thin front for CMake; tabs in recipes, `?=` for what can be overridden, targets in `.PHONY` |
| Python (tests and scripts only) | 4 spaces, standard library, PEP 8, type hints, never `shell=True`; 3.10 or newer |
| Shell | POSIX `#!/bin/sh`, a header comment, `set -eu`, quoted expansions; wrappers only |
| Markdown | Tables for reference, prose for reasons, relative links, a language on each code block |
| JSON | 2 spaces, `snake_case` keys |
| `.hbc`, `.f`, `.eqy` | One item to a line, with the narrowest scope; let the test scripts write `.eqy` |
| Test case files (`args.txt`, `bug.txt`, `options`) | Plain text, no comments, exactly what the runner reads |

The 3-line comment limit also holds for CMake, Makefile and Python, docstrings included.
`scripts/check_comment_length.py` checks it for these, C++ and YAML. Test inputs and golden files
are exempt.

## Commits and pull requests

Branch from `main`. Keep one change to a commit, each one building and passing the tests. Write
an imperative summary of up to 72 characters, then why.

## License

hdlbridge is under [Apache-2.0](LICENSE). As its section 5 says, what you submit to be included
is under the same license unless you state otherwise. Don't add third-party code or designs to
the repository; test cores stay as submodules under their own licenses.
