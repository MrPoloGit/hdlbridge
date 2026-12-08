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

# Set conversion options and output style
hdlbridge --to sv --opt record=flatten --style indent=2 top.vhd -o out/

# Read arguments from a file
hdlbridge -F project.f
```

## License

Apache-2.0.
