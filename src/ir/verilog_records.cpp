// verilog_records.cpp - bit positions, record layouts and packed array elements.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <ranges>

#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"

namespace hb::ir
{

void verilog_lowerer::fail(const std::string &why)
{
    if (std::find(errors_.begin(), errors_.end(), why) == errors_.end()) {
        errors_.push_back(why);
    }
}

std::string_view verilog_lowerer::store(const std::string &text)
{
    if (text.empty()) {
        return {};
    }
    char *data = arena_.allocate_bytes(text.size(), 1);
    std::copy(text.begin(), text.end(), data);
    return {data, text.size()};
}

expr *verilog_lowerer::make(expr_kind kind)
{
    auto *node = arena_.make<expr>();
    node->kind = kind;
    return node;
}

expr *verilog_lowerer::int_const(long long value)
{
    expr *node = make(expr_kind::INT_CONST);
    node->text = store(std::to_string(value));
    return node;
}

expr *verilog_lowerer::name_ref(std::string_view text)
{
    expr *node = make(expr_kind::NAME);
    node->text = text;
    return node;
}

// The operands are shared, never changed: lowering copies a node before it edits it.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
expr *verilog_lowerer::binary(binary_op op, const expr *a, const expr *b)
{
    expr *node = make(expr_kind::BINARY);
    node->bop = op;
    node->a = shared(a);
    node->b = shared(b);
    return node;
}

stmt *verilog_lowerer::make_stmt(stmt_kind kind)
{
    auto *node = arena_.make<stmt>();
    node->kind = kind;
    return node;
}

stmt *verilog_lowerer::assign_stmt(std::string_view target, expr *value)
{
    stmt *node = make_stmt(stmt_kind::ASSIGN);
    node->target = target;
    node->value = value;
    node->is_variable = true;
    return node;
}

void verilog_lowerer::declare(std::string_view name, const type &kind, bool packed)
{
    scopes_.back()[key(name)] = bound_name{kind, packed};
}

const bound_name *verilog_lowerer::lookup(std::string_view name) const
{
    std::string key = this->key(name);
    for (const auto &scope : std::views::reverse(scopes_)) {
        if (auto found = scope.find(key); found != scope.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

const record_type *verilog_lowerer::find_record(std::string_view name) const
{
    auto it = records_.find(key(name));
    return it == records_.end() ? nullptr : it->second;
}

position verilog_lowerer::plus(const position &a, const position &b)
{
    position out;
    out.constant = a.constant + b.constant;
    if (a.symbolic && b.symbolic) {
        out.symbolic = binary(binary_op::ADD, a.symbolic, b.symbolic);
    } else {
        out.symbolic = a.symbolic ? a.symbolic : b.symbolic;
    }
    return out;
}

position verilog_lowerer::scaled(const position &a, long long factor)
{
    position out;
    out.constant = a.constant * factor;
    if (a.symbolic) {
        out.symbolic =
            factor == 1 ? a.symbolic : binary(binary_op::MUL, a.symbolic, int_const(factor));
    }
    return out;
}

expr *verilog_lowerer::position_expr(const position &p)
{
    if (!p.symbolic) {
        return int_const(p.constant);
    }
    if (p.constant == 0) {
        return p.symbolic;
    }
    // A narrow index is widened by hand, or Verilator warns that the sum widens it.
    expr *index = spell_out_extension(p.symbolic, 32);
    return p.constant > 0 ? binary(binary_op::ADD, index, int_const(p.constant))
                          : binary(binary_op::SUB, index, int_const(-p.constant));
}

position verilog_lowerer::from_expr(expr *e)
{
    position out;
    long long value = 0;
    if (e && e->kind == expr_kind::INT_CONST &&
        std::from_chars(e->text.data(), e->text.data() + e->text.size(), value).ec == std::errc{}) {
        out.constant = value;
    } else {
        out.symbolic = e;
    }
    return out;
}

// The width of a declared type in bits: one element, or with `whole` an array's every element.
std::optional<position> verilog_lowerer::type_width(const type &t, bool whole)
{
    position width;
    if (t.is_string) {
        fail("a VHDL string is not supported in Verilog output");
        return std::nullopt;
    }
    if (!t.record_type_name.empty()) {
        const record_type *record = find_record(t.record_type_name);
        if (!record) {
            fail(std::format("unknown record type '{}'", t.record_type_name));
            return std::nullopt;
        }
        for (const record_field &field : record->fields) {
            std::optional<position> part = type_width(field.kind, true);
            if (!part) {
                return std::nullopt;
            }
            width = plus(width, *part);
        }
    } else if (t.is_char) {
        width.constant = 8;
    } else if (t.width_hi_expr) {
        width = plus(from_expr(binary(binary_op::SUB, t.width_hi_expr, t.width_lo_expr)),
                     position{1, nullptr});
    } else if (!t.width_expr.empty()) {
        width.symbolic = name_ref(store("(" + std::string(t.width_expr) + ")"));
        width.constant = 1 - t.low;
    } else {
        width.constant = t.width;
    }
    return whole && t.array_depth > 0 ? scaled(width, t.array_depth) : width;
}

// Where a record's field sits: the first declared field is at the least significant bits, as in
// the SystemVerilog output and in GHDL's own synthesis.
bool verilog_lowerer::field_layout(const record_type &r, std::string_view field, position &offset,
                                   const type *&kind)
{
    offset = {};
    for (const record_field &f : r.fields) {
        if (hb::common::case_insensitive_equal(f.name, field)) {
            kind = &f.kind;
            return true;
        }
        std::optional<position> width = type_width(f.kind, true);
        if (!width) {
            return false;
        }
        offset = plus(offset, *width);
    }
    fail(std::format("record '{}' has no field '{}'", r.name, field));
    return false;
}

// `inner` cut to `width` bits from bit `low`: a plain part-select where both are constant.
expr *verilog_lowerer::make_window(expr *inner, position low, position width)
{
    if (!split_inout_.empty() && inner->kind == expr_kind::NAME) {
        if (auto split = split_inout_.find(key(inner->text)); split != split_inout_.end()) {
            return window_of_leaf(split->second, inner, low, width);
        }
    }
    expr *node = make(expr_kind::SLICE);
    node->a = inner;
    if (!low.symbolic && !width.symbolic) {
        node->slice_lo = static_cast<int>(low.constant);
        node->slice_hi = static_cast<int>(low.constant + width.constant - 1);
    } else if (!width.symbolic && width.constant == 1) {
        node->kind = expr_kind::INDEX;
        node->b = position_expr(low);
    } else if (!width.symbolic) {
        node->slice_lo_expr = position_expr(low);
        node->indexed_width = static_cast<int>(width.constant);
    } else {
        node->slice_lo_expr = position_expr(low);
        node->slice_hi_expr = position_expr(plus(plus(low, width), position{-1, nullptr}));
    }
    windows_[node] = window{inner, low, width};
    return node;
}

window verilog_lowerer::as_window(expr *e) const
{
    auto it = windows_.find(e);
    return it != windows_.end() ? it->second : window{e, {}, {}};
}

// A product of two positions, either of which may depend on a generic.
position verilog_lowerer::times(const position &a, const position &b)
{
    if (!a.symbolic) {
        return scaled(b, a.constant);
    }
    if (!b.symbolic) {
        return scaled(a, b.constant);
    }
    return position{0, binary(binary_op::MUL, position_expr(a), position_expr(b))};
}

// Where array element `index` starts in the packed vector the array becomes: the leftmost
// element is at the top, as in a SystemVerilog packed array.
std::optional<position> verilog_lowerer::array_offset(const type &array, expr *index)
{
    type element = array;
    element.array_depth = 0;
    std::optional<position> width = type_width(element, true);
    if (!width || array.array_left_expr || array.array_right_expr) {
        fail("a packed array whose bounds depend on a generic is not supported in Verilog output "
             "yet");
        return std::nullopt;
    }
    index = spell_out_extension(index, 32);
    position at = from_expr(index);
    if (!at.symbolic) {
        long long place = array.array_descending ? array.array_left - at.constant
                                                 : at.constant - array.array_left;
        return scaled(*width, array.array_depth - 1 - place);
    }
    // Descending: (index - right) * width; ascending: (right - index) * width.
    position distance =
        array.array_descending
            ? plus(at, position{-array.array_right, nullptr})
            : position{0, binary(binary_op::SUB, int_const(array.array_right), at.symbolic)};
    return times(distance, *width);
}

} // namespace hb::ir
