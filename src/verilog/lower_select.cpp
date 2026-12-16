// lower_select.cpp - bit, part and word selects, read and written.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

namespace hb::verilog
{

namespace
{

using ir_kind = hb::ir::expr_kind;

// The name a chain of selects starts from.
const expr &root_of(const expr &e)
{
    const expr *at = &e;
    while (at->a && at->kind != expr_kind::NAME) {
        at = at->a;
    }
    return *at;
}

} // namespace

expression_type lowerer::select_type(const expr &e)
{
    if (e.kind == expr_kind::BIT_SELECT) {
        const symbol *s = e.a->kind == expr_kind::NAME ? find(e.a->text) : nullptr;
        if (s && s->is_memory) {
            return {s->width, s->is_signed};
        }
        return {constant_amount(1), false};
    }
    if (e.kind == expr_kind::PART_SELECT) {
        return {add(subtract(evaluate(*e.b), evaluate(*e.c)), constant_amount(1)), false};
    }
    return {evaluate(*e.c), false};
}

// An index into something declared from `low` to `high`: a constant, or a signal.
hb::ir::expr *lowerer::lower_index(const expr &e, const amount &low, const amount &high)
{
    if (is_constant_expression(e)) {
        amount at = evaluate(e);
        if (low.is_constant() && high.is_constant() && at.is_constant() &&
            (at.value < low.value || at.value > high.value)) {
            error(e.loc,
                  std::format("index {} is outside {} to {}", at.value, low.value, high.value));
        }
        return at.is_constant() ? integer_constant(at.value) : integer_tree(e);
    }
    expression_type type = self_type(e);
    bool can_be_outside = !low.is_constant() || !high.is_constant() || low.value != 0 ||
                          !type.width.is_constant() || type.width.value > 30 ||
                          (1LL << type.width.value) - 1 > high.value;
    if (can_be_outside && !options_.to_verilog) { // Verilog output does what its source did
        warn(e.loc,
             "this index can leave the declared range: Verilog then reads x and writes nothing, "
             "but a VHDL simulation stops",
             "INDEX");
    }
    return lower_expr(e, type.width, type.is_signed);
}

hb::ir::expr *lowerer::lower_word(const expr &e, symbol &memory)
{
    bool is_ascending = memory.first.value <= memory.last.value;
    hb::ir::expr *name = node(ir_kind::NAME, memory.width, memory.is_signed);
    name->text = memory.name;
    hb::ir::expr *word = node(ir_kind::INDEX, memory.width, memory.is_signed);
    word->a = name;
    word->b = lower_index(*e.b, is_ascending ? memory.first : memory.last,
                          is_ascending ? memory.last : memory.first);
    return word;
}

hb::ir::expr *lowerer::lower_select(const expr &e)
{
    const expr &root = root_of(e);
    symbol *s = root.kind == expr_kind::NAME ? find(root.text) : nullptr;
    if (!s) {
        error(e.loc, std::format("'{}' isn't declared", root.text));
        return literal("0", constant_amount(1));
    }
    if (s->is_memory && e.a->kind == expr_kind::NAME) {
        if (e.kind != expr_kind::BIT_SELECT) {
            error(e.loc, "selecting a range of memory words isn't supported");
        }
        return lower_word(e, *s);
    }
    hb::ir::expr *base = nullptr;
    if (e.a->kind == expr_kind::NAME) {
        base = lower_name(*e.a);
    } else if (s->is_memory && e.a->kind == expr_kind::BIT_SELECT &&
               e.a->a->kind == expr_kind::NAME) {
        base = lower_word(*e.a, *s);
    }
    if (!base || !s->is_vector || s->is_integer) {
        error(e.loc, std::format("bits can't be selected from '{}' like this{}", s->name,
                                 s->is_integer ? "; give the parameter a range" : ""));
        return literal("0", constant_amount(1));
    }
    if (e.kind != expr_kind::BIT_SELECT) {
        return lower_part(e, base, *s);
    }
    hb::ir::expr *at = lower_index(*e.b, s->lsb, s->msb);
    bool is_fixed = is_constant_expression(*e.b) && evaluate(*e.b).is_constant();
    hb::ir::expr *bit = node(is_fixed ? ir_kind::SLICE : ir_kind::INDEX, constant_amount(1), false);
    bit->a = base;
    if (is_fixed) {
        bit->slice_hi = static_cast<int>(evaluate(*e.b).value);
        bit->slice_lo = bit->slice_hi;
    } else {
        bit->b = at;
    }
    return bit;
}

// a[m:l], a[b+:w] or a[b-:w] of a vector declared as `s`.
hb::ir::expr *lowerer::lower_part(const expr &e, hb::ir::expr *base, const symbol &s)
{
    amount width = select_type(e).width;
    // A width that uses a parameter or genvar may be empty only for the values tried here:
    // Verilog elaborates it for the real ones, as it did the source.
    if (width.value <= 0 && (!options_.to_verilog || width.is_constant())) {
        error(e.loc, "this part-select runs the wrong way for the signal's range");
        return base;
    }
    hb::ir::expr *part = node(ir_kind::SLICE, width, false);
    part->a = base;
    bool is_range = e.kind == expr_kind::PART_SELECT;
    bool is_down = e.kind == expr_kind::DOWN_SELECT;
    amount span = subtract(width, constant_amount(1));
    if (is_range || is_constant_expression(*e.b)) {
        amount start = evaluate(*e.b);
        amount high = is_range || is_down ? start : add(start, span);
        amount low = subtract(high, span);
        if ((high.is_constant() && s.msb.is_constant() && high.value > s.msb.value) ||
            (low.is_constant() && s.lsb.is_constant() && low.value < s.lsb.value)) {
            error(e.loc, std::format("this part-select leaves the range of '{}'", s.name));
        }
        part->slice_hi = static_cast<int>(high.value);
        part->slice_lo = static_cast<int>(low.value);
        if (!high.is_constant() || !low.is_constant()) {
            part->slice_hi_expr = amount_tree(high);
            part->slice_lo_expr = amount_tree(low);
            // A loop variable may be in there, which Verilog only takes in the '+:' form.
            if (!is_range && width.is_constant()) {
                part->indexed_width = static_cast<int>(width.value);
            } else if (!is_range) {
                part->indexed_width_expr = amount_tree(width);
            }
        }
        return part;
    }
    hb::ir::expr *start = lower_own(*e.b);
    if (!options_.to_verilog) {
        warn(e.loc, "a VHDL simulation stops if this moving part-select leaves the signal",
             "INDEX");
    }
    auto *other = arena_.make<hb::ir::expr>(); // start + span, as an integer
    other->kind = ir_kind::BINARY;
    other->bop = is_down ? hb::ir::binary_op::SUB : hb::ir::binary_op::ADD;
    other->a = start;
    other->b = span.is_constant() ? integer_constant(span.value) : amount_tree(span);
    part->slice_hi_expr = is_down ? start : other;
    part->slice_lo_expr = is_down ? other : start;
    if (span.is_constant()) {
        part->indexed_width = static_cast<int>(span.value) + 1;
    } else {
        part->indexed_width_expr = amount_tree(width);
    }
    return part;
}

bool lowerer::lower_target(const expr &e, target &out)
{
    bool is_target = e.kind == expr_kind::NAME || e.kind == expr_kind::BIT_SELECT ||
                     e.kind == expr_kind::PART_SELECT || e.kind == expr_kind::UP_SELECT ||
                     e.kind == expr_kind::DOWN_SELECT;
    if (!is_target) {
        error(e.loc, "this can't be assigned to; a signal or a part of one can");
        return false;
    }
    const expr &root = root_of(e);
    out.signal = root.kind == expr_kind::NAME ? find(root.text) : nullptr;
    if (!out.signal) {
        error(e.loc, std::format("'{}' isn't declared", root.text));
        return false;
    }
    out.signal->is_used = true;
    if (out.signal->is_constant() || out.signal->dir == direction::INPUT) {
        error(e.loc, std::format("'{}' can't be assigned to", out.signal->name));
        return false;
    }
    if (e.kind == expr_kind::NAME) {
        if (out.signal->is_memory) {
            error(e.loc, "assigning a whole memory isn't supported");
            return false;
        }
        out.select = nullptr;
        out.width = out.signal->width;
        return true;
    }
    out.select = lower_select(e);
    out.width = width_of(out.select);
    return out.select->kind == ir_kind::SLICE || out.select->kind == ir_kind::INDEX;
}

} // namespace hb::verilog
