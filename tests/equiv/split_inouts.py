# split_inouts.py - rewrites a Yosys JSON netlist so that EQY can compare 'inout' ports.
# SPDX-License-Identifier: Apache-2.0
"""The solver has no high impedance, so each inout port becomes three: `<name>__ext` (input: what
the rest of the circuit drives), `<name>__en` and `<name>__out` (outputs: when and what the design
drives). Inside, the net reads the design's value while it drives and `__ext` otherwise.

Both sides of a proof go through this, after `flatten`, `tribuf` and `simplemap`.
"""

from __future__ import annotations

from collections.abc import Callable

# Each tri-state cell type, with the name of its enable port.
TRISTATE = {"$tribuf": "EN", "$_TBUF_": "E"}


def mux(a: list, b: list, select, y: list) -> dict:
    """A `$mux` cell: y = select ? b : a."""
    return {"hide_name": 1, "type": "$mux", "parameters": {"WIDTH": format(len(y), "032b")},
            "attributes": {}, "port_directions": {"A": "input", "B": "input", "S": "input",
                                                  "Y": "output"},
            "connections": {"A": a, "B": b, "S": [select], "Y": y}}


def split_inouts(design: dict, top: str) -> None:
    module = design["modules"][top]
    ports, cells, names = module["ports"], module["cells"], module["netnames"]
    drivers = {}  # net -> (tri-state cell, bit number in it)
    others = set()  # nets driven by something else
    used = [1]
    for name, cell in cells.items():
        for port, bits in cell["connections"].items():
            used += [b for b in bits if isinstance(b, int)]
            if cell.get("port_directions", {}).get(port) != "output":
                continue
            for index, bit in enumerate(bits):
                if cell["type"] not in TRISTATE:
                    others.add(bit)
                elif bit in drivers:
                    raise RuntimeError(f"{top}: two tri-state drivers on one bit")
                else:
                    drivers[bit] = (name, index)
    for entry in list(ports.values()) + list(names.values()):
        used += [b for b in entry["bits"] if isinstance(b, int)]
    fresh: Callable[[], int] = iter(range(max(used) + 1, 1 << 30)).__next__

    added = []

    def add_port(name: str, direction: str, bits: list) -> None:
        ports[name] = {"direction": direction, "bits": bits}
        names[name] = {"hide_name": 0, "bits": bits, "attributes": {}}

    found = False
    for name in [n for n, p in ports.items() if p["direction"] == "inout"]:
        found = True
        bits = ports.pop(name)["bits"]
        external = [fresh() for _ in bits]
        enable, value = [], []
        for number, bit in enumerate(bits):
            if bit in others:
                raise RuntimeError(f"{top}: inout '{name}' is driven without a tri-state")
            if bit not in drivers:  # never driven: the outside decides
                added.append(mux([external[number]], [external[number]], "0", [bit]))
                enable.append("0")
                value.append("0")
                continue
            cell, index = drivers[bit]
            on = cells[cell]["connections"][TRISTATE[cells[cell]["type"]]][0]
            data = cells[cell]["connections"]["A"][index]
            added.append(mux([external[number]], [data], on, [bit]))
            driven = fresh()
            added.append(mux(["0"], [data], on, [driven]))
            enable.append(on)
            value.append(driven)
        add_port(f"{name}__ext", "input", external)
        add_port(f"{name}__en", "output", enable)
        add_port(f"{name}__out", "output", value)
    if not found:
        raise RuntimeError(f"{top}: no inout port to split")
    resolved = {b for c in added for b in c["connections"]["Y"]}
    for name in [n for n, c in cells.items() if c["type"] in TRISTATE]:
        if any(bit not in resolved for bit in cells[name]["connections"]["Y"]):
            raise RuntimeError(f"{top}: a tri-state drives something else than an inout port")
        del cells[name]
    for number, cell in enumerate(added):
        cells[f"$split_inouts${number}"] = cell
