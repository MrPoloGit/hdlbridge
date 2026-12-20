# hdlbridge

A lightweight command-line converter between VHDL, Verilog, and SystemVerilog.

## Goals

- Readable output that keeps your names and comments (SystemVerilog input loses its types)
- Clear errors instead of guessed logic
- Same input and options, same output
- FPGA and ASIC use

## Conversions

| From | To |
|---|---|
| VHDL | SystemVerilog, Verilog |
| Verilog | SystemVerilog, VHDL |
| SystemVerilog | Verilog, VHDL |

Only synthesizable RTL is converted, not testbenches.

## How far to trust it

Each conversion is checked by formal equivalence (`make equiv`, with planted bugs that must be
caught) and by simulation, and run on three real cores: NEORV32, PicoRV32 and Ibex. Some cases are
only bounded or simulated, not proven, and the runs report which. A construct that can't be
converted faithfully is an error or a warning, never a guess. Still review the output before
relying on it.

## Install

A release has a `.tar.gz` for Linux x86_64, a `.tar.gz` for macOS on Apple Silicon (13.3 or
later) and a `.zip` for Windows x86_64 (Windows 10 1903 or later), with `SHA256SUMS`. Unpack it
and run `bin/hdlbridge`; it needs nothing else installed.

### macOS: "cannot be opened"

The macOS binary isn't notarized by Apple, so macOS blocks a downloaded copy. In the unpacked
folder, clear the download mark once:

```sh
xattr -d com.apple.quarantine bin/hdlbridge
```

## Building

Needs CMake 3.19 or newer, Python 3 for the tests, and a C++20 compiler: GCC 13 or Clang 17 on
Linux, Xcode 16 or newer on macOS, Visual Studio 2022 17.8 or newer on Windows. The same commands
work in a Linux or macOS shell and in PowerShell:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cpack -C Release --config build/CPackConfig.cmake   # optional: the release archive
```

The binary is `build/src/driver/hdlbridge`, or `build\src\driver\Release\hdlbridge.exe` with
Visual Studio. The `Makefile` and the equivalence checks under `tests/` are used on Linux.

To release, set the version in `project()` in `CMakeLists.txt`, commit, and push the tag
`v<version>`. The workflow refuses a tag that doesn't match.

## Usage

```sh
# VHDL to SystemVerilog
hdlbridge --to sv --top-module top pkg.vhd top.vhd -o out/

# VHDL to Verilog-2005; record and array ports as one port per field or element
hdlbridge --to verilog --opt record=flatten --opt array-port=split pkg.vhd top.vhd -o out/

# SystemVerilog to Verilog-2005
hdlbridge --to verilog -D SYNTHESIS -I include pkg.sv top.sv -o out/

# SystemVerilog to VHDL-2008; array ports become one vector each
hdlbridge --to vhdl --opt array-port=flatten -D SYNTHESIS -I include pkg.sv top.sv -o out/

# Verilog to SystemVerilog
hdlbridge --to sv -D SYNTHESIS -I include top.v -o out/

# Verilog to VHDL
hdlbridge --to vhdl --std 08 top.v -o out/

# Verilog to VHDL-93
hdlbridge --to vhdl --std 93 -D SYNTHESIS -I include top.v -o out/

# Set conversion options and output style
hdlbridge --to sv --opt clocked-process=split --style indent=2 top.vhd -o out/

# Read arguments from a file
hdlbridge -F project.f

# Apply a control file
hdlbridge --to vhdl top.sv project.hbc -o out/
```

`--style` takes `indent`, `indent-char`, `line-ending` and `comments` for every output. VHDL
output also has `keyword-case`, `header=off`, `end-labels=add`, `ports=compact`, `align=on`,
`blank-lines=keep` (where the source had them), `line-width=N` (wraps at 40 or more; off by
default) and `layout=per-source` (one `.vhd` per source file, each entity after those it uses;
analyse a file after the files it needs).

A control file (`.hbc`) holds settings, which win over the command line, and warnings to turn off,
everywhere or by file and line. `set` limited to one unit or file isn't supported yet.

```
set -style indent -value 2
warn_off -code RENAME -file "rtl/legacy/*.v" -lines 40-62
```

Windows shells don't expand `*.vhd`: name each file, or list them in a `-F` file. Line endings
and byte-order marks of the inputs don't matter; outputs have LF unless
`--style line-ending=crlf`. Two outputs whose names differ only in capitals are refused on every
platform, since a Windows disk would keep one of them.

## Testing on real cores

[NEORV32](https://github.com/stnolting/neorv32) (VHDL),
[PicoRV32](https://github.com/YosysHQ/picorv32) (Verilog) and
[Ibex](https://github.com/lowRISC/ibex) (SystemVerilog) are submodules under `submodules/`,
pinned to the commits the checks expect. Their licenses are their own.

```
make neorv32     # fetches the submodule on first use
make picorv32
make ibex        # Ibex to Verilog
make ibex-vhdl   # Ibex to VHDL
```

All need [oss-cad-suite](https://github.com/YosysHQ/oss-cad-suite-build) on `PATH` and are slow.

## VHDL to Verilog-2005

One `.v` per entity. Packages, enums, records, size casts, `return` and `break` are rewritten
into what Verilog-2005 can say. A record is one packed vector; with `--opt record=flatten` a
record port becomes one port per field (`bus_addr`, `bus_data`). An array port is an error unless
`--opt array-port=flatten` (one vector) or `split` (`words_0`, `words_1`, ...). Inside the
module the original name stays, as a packed signal; for an `inout` port it does not, so its
fields and elements must be used one by one.

A message keeps a piece from a string function that only chooses among literals and its
arguments. Other pieces built from VHDL strings are left out (Verilog has no string to build
them in), with a `STRINGMSG` warning; a string function used anywhere else is an error. A generic with no
default gets `= 0`, since Verilog requires one.

## SystemVerilog to Verilog-2005

One `.v` per module; packages are not written. A package's constants and functions are copied
into the modules that use them, enum names become `localparam`s, and packed structs and
multi-dimensional arrays become vectors read by part-select (the first field in the top bits).
An unpacked array that is a port, or is used as a whole, becomes one vector too; a port needs
`--opt array-port=flatten` for that. Tasks are inlined. Assertions are dropped with a warning.

Refused with an error: interfaces, unions, classes, unpacked structs and `inside` or patterns
where the type isn't known. Some things are written out for one set of parameter values and
checked at elaboration, such as `{<<8{x}}`.

`.v` files can go to `--to verilog` as well, which rewrites them through the same path.

## Verilog to SystemVerilog

One `.sv` per module. `reg` and `wire` become `logic` (a signal on an `inout` port stays a
`wire`), and `always` blocks become `always_ff`, `always_comb` or `always_latch`. Loops declare
their own `int`. Names that SystemVerilog reserves are escaped, with a warning. Starting values
are written with the declarations.

A signal that only ever holds named constants (a state register and its `localparam`s) gets an
`enum` type of them. It stays `logic` if anything else reaches it: arithmetic, a bit of it read or
written, a value no constant names, a submodule driving it, or a port. A `case` becomes
`unique case` only where that is certain: its labels are constants that all differ, and it has a
`default` or names every value. So neither changes what the design does or what synthesis may
assume.

The code is written again, not edited: `` `define ``, `` `include `` and `` `ifdef `` come out
expanded for the `-D` and `-I` of the run, the layout is the converter's, and comments follow their
lines. Signedness and widths that Verilog implies are often written out (`$signed(..)`,
replications). Icarus compiles `unique case` but says it ignores the word.

## SystemVerilog to VHDL

SystemVerilog is read as it is for Verilog output, and goes straight from there to VHDL: no Verilog
is written in between. What the section above says about packages, structs and arrays holds here
too, and `--opt array-port=flatten` is needed for unpacked array ports. The output is then as in
the next section. `--std 93` can't size a generic by another parameter, so use VHDL-2008 for Ibex.

## Verilog to VHDL

One `.vhd` per module, VHDL-2008 unless `--std 93`. Parameters stay generics, and `-G` changes
a default of the top module's. Ports keep the types they were declared with. A variable declared
in a named block becomes `<block>_<name>`; `$readmemh` contents are written into the VHDL.

Refused with an error: delays and event waits, `specify`, `defparam`, hierarchical names, arrays
of instances, `parameter` inside `generate` (use `localparam`), memories in functions, and for
`--std 93` a parameter whose default or width uses another parameter.

Behaviour to know about, each with a warning:

- Where widths depend on parameters, the defaults decide which is larger. The VHDL stops at
  elaboration for values that would decide differently.
- A generic whose width or default names another generic is accepted by GHDL under VHDL-2008;
  the 2008 standard itself does not allow that, so other tools may not.
- Parameter arithmetic that VHDL integers lack (shifts, bit operators) calls `hb_` functions;
  those an entity uses are in a package ahead of it in the same file.
- A `full_case` in combinational logic takes its last branch when nothing matches.
- A function reading a signal that is not an argument updates when that signal changes, as
  synthesis does; a Verilog simulation may not.

## License

Apache-2.0.
