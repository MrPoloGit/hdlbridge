# hdlbridge

A lightweight command-line converter between VHDL, Verilog, and SystemVerilog.

## Goals

- Readable output that keeps your names and comments (SystemVerilog input may lose some depending on how I handle this)
- Clear errors instead of guessed logic
- Same input and options, same output
- FPGA and ASIC use

## Planned conversions

| From | To |
|---|---|
| VHDL | SystemVerilog, Verilog |
| Verilog | VHDL |
| SystemVerilog | Verilog, VHDL |

VHDL to SystemVerilog comes first. SystemVerilog input goes through
[sv2v](https://github.com/zachjs/sv2v), which is currently the plan. Only synthesizable RTL is converted, not testbenches.

## Usage

```sh
# VHDL to SystemVerilog
hdlbridge --to sv --top-module top pkg.vhd top.vhd -o out/

# Verilog to VHDL
hdlbridge --to vhdl --std 08 top.v -o out/

# Verilog to VHDL-93
hdlbridge --to vhdl --std 93 -D SYNTHESIS -I include top.v -o out/

# Set conversion options and output style
hdlbridge --to sv --opt record=flatten --style indent=2 top.vhd -o out/

# Read arguments from a file
hdlbridge -F project.f
```

## Verilog to VHDL

One `.vhd` per module, VHDL-2008 unless `--std 93`. Parameters stay generics, and `-G` changes
a default of the top module's. Ports keep the types they were declared with. A variable declared
in a named block becomes `<block>_<name>`; `$readmemh` contents are written into the VHDL.

Refused with an error: delays and event waits, `specify`, `defparam`, hierarchical names, arrays
of instances, `parameter` inside `generate` (use `localparam`), memories in functions, and for
`--std 93` a parameter whose default uses another parameter.

Behaviour to know about, each with a warning:

- Where widths depend on parameters, the defaults decide which is larger. The VHDL stops at
  elaboration for values that would decide differently.
- A `full_case` in combinational logic takes its last branch when nothing matches.
- A function reading a signal that is not an argument updates when that signal changes, as
  synthesis does; a Verilog simulation may not.

## Testing on real cores

[NEORV32](https://github.com/stnolting/neorv32) (VHDL) and
[PicoRV32](https://github.com/YosysHQ/picorv32) (Verilog) are submodules under `submodules/`,
pinned to the commits the checks expect. Their licenses are their own.

```
make neorv32     # fetches the submodule on first use
make picorv32
```

Both need [oss-cad-suite](https://github.com/YosysHQ/oss-cad-suite-build) on `PATH` and are slow.

## License

Apache-2.0.
