// verilog_ports.cpp - the ports of a Verilog module: records and arrays as the interface.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <format>
#include <utility>

#include "common/arena.hpp"
#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"

namespace hb::ir
{

using hb::common::make_array;
using hb::common::to_lower;

namespace
{

bool is_record(const type &t) { return !t.record_type_name.empty() && t.array_depth == 0; }

} // namespace

// The pieces a port is split into, each with the bits it covers in the port's packed vector. A
// record's fields run from the low bits up in declaration order; an array's first element is its
// leftmost, so it sits at the high bits. Empty, with `fail` called, when a width is not a number.
std::vector<port_leaf> verilog_lowerer::port_leaves(const type &kind, const std::string &prefix)
{
    std::vector<port_leaf> out;
    auto add = [&](std::string name, const type &piece, std::string_view field, int index) {
        std::optional<position> width = type_width(piece, true);
        if (!width || width->symbolic) {
            fail(std::format("the width of '{}' depends on a generic, which cannot be split "
                             "into a port yet",
                             name));
            return false;
        }
        out.push_back({std::move(name), field, index, piece, 0, width->constant});
        return true;
    };
    if (is_record(kind)) {
        const record_type *record = find_record(kind.record_type_name);
        if (!record) {
            fail(std::format("the record type '{}' of '{}' is not known", kind.record_type_name,
                             prefix));
            return {};
        }
        long long low = 0;
        for (const record_field &field : record->fields) {
            if (!add(prefix + "_" + std::string(field.name), field.kind, field.name, 0)) {
                return {};
            }
            out.back().low = low;
            low += out.back().width;
        }
        return out;
    }
    if (kind.array_left_expr || kind.array_right_expr) {
        fail(std::format("the bounds of array '{}' depend on a generic, which cannot be split "
                         "into ports yet",
                         prefix));
        return {};
    }
    type element = kind;
    element.array_depth = 0;
    int step = kind.array_right >= kind.array_left ? 1 : -1;
    for (int k = 0; k < kind.array_depth; ++k) {
        int index = kind.array_left + k * step;
        if (index < 0) {
            fail(std::format("array '{}' has a negative index, which has no port name", prefix));
            return {};
        }
        if (!add(prefix + "_" + std::to_string(index), element, {}, index)) {
            return {};
        }
    }
    for (std::size_t k = 0; k < out.size(); ++k) {
        out[k].low = static_cast<long long>(out.size() - 1 - k) * out[k].width;
    }
    return out;
}

// Whether a port of this type is split into ports with the options given.
bool verilog_lowerer::splits_port(const type &kind) const
{
    if (kind.array_depth > 0) {
        return options_.arrays == array_ports::SPLIT;
    }
    return is_record(kind) && options_.flatten_records;
}

// What a window of `whole`, a split 'inout' port, is: the piece it lies in, whole or in part.
expr *verilog_lowerer::window_of_leaf(const std::vector<port_leaf> &leaves, const expr *whole,
                                      position low, position width)
{
    if (low.symbolic || width.symbolic) {
        fail(std::format("a field or element of the 'inout' port '{}' chosen at run time cannot "
                         "be told apart once the port is split",
                         whole->text));
        return shared(whole);
    }
    for (const port_leaf &leaf : leaves) {
        if (low.constant < leaf.low || low.constant + width.constant > leaf.low + leaf.width) {
            continue;
        }
        if (low.constant == leaf.low && width.constant == leaf.width) {
            return name_ref(store(leaf.name));
        }
        return make_window(name_ref(store(leaf.name)), position{low.constant - leaf.low, nullptr},
                           width);
    }
    fail(std::format("a part of the 'inout' port '{}' spans several of its fields or elements",
                     whole->text));
    return shared(whole);
}

// Whether `name` is already taken by a port, signal or constant of the module.
bool verilog_lowerer::name_taken(std::string_view name) const
{
    std::string key = to_lower(name);
    auto same = [&](std::string_view other) { return to_lower(other) == key; };
    return std::any_of(m_.ports.begin(), m_.ports.end(),
                       [&](const port &p) { return same(p.name); }) ||
           std::any_of(m_.signals.begin(), m_.signals.end(),
                       [&](const signal &s) { return same(s.name); }) ||
           std::any_of(m_.localparams.begin(), m_.localparams.end(),
                       [&](const localparam &p) { return same(p.name); }) ||
           std::any_of(m_.generics.begin(), m_.generics.end(),
                       [&](const generic &g) { return same(g.name); });
}

// The ports as Verilog has them. A record port with `record=flatten`, or an array port with
// `array-port=split`, becomes one port per piece; the module keeps a packed signal of the port's
// own name, so its body does not change. `array-port=flatten` just makes the vector one.
void verilog_lowerer::lower_ports()
{
    std::vector<port> ports;
    std::vector<signal> signals(m_.signals.begin(), m_.signals.end());
    std::vector<concurrent_assign> assigns(m_.assigns.begin(), m_.assigns.end());
    for (port &p : m_.ports) {
        bool array = p.kind.array_depth > 0;
        bool split = array ? options_.arrays == array_ports::SPLIT
                           : is_record(p.kind) && options_.flatten_records;
        if (!split) {
            p.kind = array && options_.arrays == array_ports::FLATTEN ? pack_array(p.kind)
                                                                      : flat(p.kind, p.name);
            ports.push_back(p);
            continue;
        }
        if (p.dir == port_dir::INOUT) {
            // Bidirectional nets cannot be joined into a vector: each piece is its own port, and
            // the body reads and drives it by name (make_window).
            for (const port_leaf &leaf : split_inout_[to_lower(p.name)]) {
                if (name_taken(leaf.name)) {
                    fail(std::format("the name '{}' for a piece of port '{}' is already used",
                                     leaf.name, p.name));
                    continue;
                }
                port q = p;
                q.name = store(leaf.name);
                q.kind =
                    leaf.kind.array_depth > 0 ? pack_array(leaf.kind) : flat(leaf.kind, q.name);
                ports.push_back(q);
            }
            continue;
        }
        std::string_view whole = p.name;
        type packed = array ? pack_array(p.kind) : flat(p.kind, p.name);
        signals.push_back(signal{whole, packed, {}, p.line});
        std::vector<std::pair<long long, expr *>> pieces; // by low bit
        for (const port_leaf &leaf : port_leaves(p.kind, std::string(p.name))) {
            if (name_taken(leaf.name)) {
                fail(std::format("the name '{}' for a piece of port '{}' is already used",
                                 leaf.name, p.name));
                continue;
            }
            port q = p;
            q.name = store(leaf.name);
            q.kind = leaf.kind.array_depth > 0 ? pack_array(leaf.kind) : flat(leaf.kind, q.name);
            ports.push_back(q);
            if (p.dir == port_dir::OUTPUT) {
                concurrent_assign drive;
                drive.target = q.name;
                drive.value = make_window(name_ref(whole), position{leaf.low, nullptr},
                                          position{leaf.width, nullptr});
                drive.line = p.line;
                assigns.push_back(drive);
            } else {
                pieces.emplace_back(leaf.low, name_ref(q.name));
            }
        }
        if (p.dir == port_dir::INPUT && !pieces.empty()) {
            // Written from the low bits up, each new piece going on the left.
            std::sort(pieces.begin(), pieces.end(),
                      [](const auto &a, const auto &b) { return a.first < b.first; });
            expr *joined = pieces.front().second;
            for (std::size_t i = 1; i < pieces.size(); ++i) {
                joined = binary(binary_op::CONCAT, pieces[i].second, joined);
            }
            concurrent_assign gather;
            gather.target = whole;
            gather.value = joined;
            gather.line = p.line;
            assigns.push_back(gather);
        }
    }
    m_.ports = make_array<port>(arena_, ports);
    m_.signals = make_array<signal>(arena_, signals);
    m_.assigns = make_array<concurrent_assign>(arena_, assigns);
}

// What a connection to a split port turns into: one connection per piece, each the matching
// field or element of what was connected, so it reads the way the split port names it.
void verilog_lowerer::expand_port_connection(const connection &c, std::vector<connection> &out)
{
    bool declared = !c.port_kind.record_type_name.empty() || c.port_kind.array_depth > 0;
    std::optional<type> kind;
    if (declared) {
        kind = c.port_kind;
    } else if (c.actual) {
        kind = type_of(c.actual);
    }
    bool array = kind && kind->array_depth > 0;
    bool split = array ? options_.arrays == array_ports::SPLIT
                       : kind && is_record(*kind) && options_.flatten_records;
    if (!split || !kind) {
        out.push_back(c);
        return;
    }
    // A record value: its fields are the pieces. Anything else must be a name to select from.
    const expr *root = c.actual;
    bool construct = root && root->kind == expr_kind::RECORD_CONSTRUCT;
    while (root && !construct &&
           (root->kind == expr_kind::FIELD || root->kind == expr_kind::INDEX)) {
        root = root->a;
    }
    const bound_name *bound = root && root->kind == expr_kind::NAME ? lookup(root->text) : nullptr;
    // A word of a memory is fine: it connects as `memory[i]`, and a field of it is a part-select.
    if (root && !construct && !bound) {
        fail(std::format("what is connected to port '{}' is not a signal or port that Verilog "
                         "can take apart",
                         c.name));
        out.push_back(c);
        return;
    }
    for (const port_leaf &leaf : port_leaves(*kind, std::string(c.name))) {
        connection part = c;
        part.name = store(leaf.name);
        part.port_kind = type{};
        if (!c.actual) {
            part.actual = nullptr; // 'open' stays open, piece by piece
        } else if (construct) {
            part.actual = field_of_construct(*c.actual, leaf.field);
            if (!part.actual) {
                fail(std::format("the record given to port '{}' has no value for field '{}'",
                                 c.name, leaf.field));
            }
        } else {
            expr *select = make(array ? expr_kind::INDEX : expr_kind::FIELD);
            select->a = c.actual;
            if (array) {
                select->b = int_const(leaf.index);
            } else {
                select->text = leaf.field;
            }
            part.actual = select;
        }
        out.push_back(part);
    }
}

// The value a record aggregate gives to `field`, or null.
expr *verilog_lowerer::field_of_construct(const expr &record, std::string_view field)
{
    for (std::size_t i = 0; i < record.field_names.size() && i < record.args.size(); ++i) {
        if (to_lower(record.field_names[i]) == to_lower(field)) {
            return record.args[i];
        }
    }
    return nullptr;
}

} // namespace hb::ir
