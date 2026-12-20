// lower_expr.cpp - expressions, sized and signed as IEEE 1364-2005 section 5.4 says.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

namespace hb::verilog
{

namespace
{

using hb::ir::binary_op;
using ir_kind = hb::ir::expr_kind;
using hb::ir::unary_op;

bool arithmetic_operator(std::string_view text, binary_op &out)
{
    static const std::map<std::string_view, binary_op> table = {
        {"+", binary_op::ADD},           {"-", binary_op::SUB},
        {"*", binary_op::MUL},           {"/", binary_op::DIV},
        {"%", binary_op::REM},           {"&", binary_op::LOGICAL_AND},
        {"|", binary_op::LOGICAL_OR},    {"^", binary_op::LOGICAL_XOR},
        {"^~", binary_op::LOGICAL_XNOR}, {"~^", binary_op::LOGICAL_XNOR},
    };
    auto found = table.find(text);
    if (found == table.end()) {
        return false;
    }
    out = found->second;
    return true;
}

bool comparison_operator(std::string_view text, binary_op &out)
{
    static const std::map<std::string_view, binary_op> table = {
        {"==", binary_op::EQ},   {"===", binary_op::EQ}, {"!=", binary_op::NEQ},
        {"!==", binary_op::NEQ}, {"<", binary_op::LT},   {"<=", binary_op::LTE},
        {">", binary_op::GT},    {">=", binary_op::GTE},
    };
    auto found = table.find(text);
    if (found == table.end()) {
        return false;
    }
    out = found->second;
    return true;
}

bool is_shift(std::string_view op)
{
    return op == "<<" || op == ">>" || op == "<<<" || op == ">>>" || op == "**";
}

// Whether the low bits of `e` depend only on the low bits of its operands, so that it can be
// worked out at the target's width whichever of the two is wider.
bool is_low_closed(const expr &e)
{
    using kind = hb::verilog::expr_kind;
    if (e.kind == kind::TERNARY) {
        return is_low_closed(*e.b) && is_low_closed(*e.c);
    }
    if (e.kind == kind::UNARY) {
        return (e.text != "-" && e.text != "~" && e.text != "+") || is_low_closed(*e.a);
    }
    if (e.kind != kind::BINARY) {
        return true;
    }
    if (e.text == "<<" || e.text == "<<<") {
        return is_low_closed(*e.a);
    }
    if (e.text == "/" || e.text == "%" || e.text == ">>" || e.text == ">>>" || e.text == "**") {
        return false;
    }
    binary_op op = binary_op::ADD;
    return !arithmetic_operator(e.text, op) || (is_low_closed(*e.a) && is_low_closed(*e.b));
}

// Whether cutting the result of `op` to its low bits equals doing it on the low bits.
bool keeps_low_bits(binary_op op)
{
    return op == binary_op::ADD || op == binary_op::SUB || op == binary_op::MUL ||
           op == binary_op::LOGICAL_AND || op == binary_op::LOGICAL_OR ||
           op == binary_op::LOGICAL_XOR || op == binary_op::LOGICAL_XNOR;
}

// A number that fits a VHDL integer and reads the same as one.
bool is_small_literal(const expr &e, bool is_signed)
{
    if (e.kind != hb::verilog::expr_kind::NUMBER ||
        e.bits.find_first_of("xz") != std::string_view::npos) {
        return false;
    }
    if (is_signed && e.bits.front() == '1') {
        return false;
    }
    std::size_t first = e.bits.find('1');
    return first == std::string_view::npos || e.bits.size() - first <= 30;
}

} // namespace

hb::ir::expr *lowerer::node(hb::ir::expr_kind kind, const amount &width, bool is_signed)
{
    auto *e = arena_.make<hb::ir::expr>();
    e->kind = kind;
    e->width = static_cast<int>(width.value);
    e->is_signed = is_signed;
    if (!width.is_constant()) {
        widths_[e] = width;
        e->width_expr = amount_tree(width);
    }
    return e;
}

std::string_view lowerer::number_bits(long long value, long long width)
{
    std::string bits;
    for (long long i = width - 1; i >= 0; --i) {
        bits += ((value >> std::min(i, 63LL)) & 1) != 0 ? '1' : '0';
    }
    return keep(bits);
}

// The literal two literals make, or nullptr: constant tables then read as constants.
hb::ir::expr *lowerer::folded(binary_op op, const hb::ir::expr *a, const hb::ir::expr *b,
                              const amount &width)
{
    auto is_number = [](const hb::ir::expr *e) {
        return e->kind == ir_kind::BIT_VECTOR_CONST && !e->width_expr && e->text.size() <= 64 &&
               e->text.find_first_not_of("01") == std::string_view::npos;
    };
    if (!is_number(a) || !is_number(b) || !width.is_constant() || width.value > 64) {
        return nullptr;
    }
    auto number = [](std::string_view bits) {
        unsigned long long value = 0;
        for (char bit : bits) {
            value = (value << 1U) | (bit == '1' ? 1U : 0U);
        }
        return value;
    };
    unsigned long long x = number(a->text);
    unsigned long long y = number(b->text);
    unsigned long long result = 0;
    if (op == binary_op::ADD) {
        result = x + y;
    } else if (op == binary_op::SUB) {
        result = x - y;
    } else if (op == binary_op::MUL) {
        result = x * y;
    } else if (op == binary_op::LOGICAL_AND) {
        result = x & y;
    } else if (op == binary_op::LOGICAL_OR) {
        result = x | y;
    } else if (op == binary_op::LOGICAL_XOR) {
        result = x ^ y;
    } else {
        return nullptr;
    }
    return literal(number_bits(static_cast<long long>(result), width.value), width);
}

hb::ir::expr *lowerer::binary(binary_op op, hb::ir::expr *a, hb::ir::expr *b, const amount &width,
                              bool is_signed)
{
    if (hb::ir::expr *value = folded(op, a, b, width)) {
        return value;
    }
    hb::ir::expr *e = node(ir_kind::BINARY, width, is_signed);
    e->bop = op;
    e->a = a;
    e->b = b;
    return e;
}

hb::ir::expr *lowerer::unary(unary_op op, hb::ir::expr *a, const amount &width)
{
    hb::ir::expr *e = node(ir_kind::UNARY, width, a->is_signed);
    e->uop = op;
    e->a = a;
    return e;
}

amount lowerer::width_of(const hb::ir::expr *e) const
{
    auto found = widths_.find(e);
    return found != widths_.end() ? found->second : constant_amount(e->width);
}

hb::ir::expr *lowerer::coerce(hb::ir::expr *e, const amount &width, bool is_signed)
{
    amount from = width_of(e);
    if (from.is_same(width)) {
        return e;
    }
    if (e->kind == ir_kind::BIT_VECTOR_CONST && from.is_constant() && width.is_constant()) {
        auto size = static_cast<std::size_t>(width.value);
        std::string bits(e->text);
        if (bits.size() < size) {
            bits.insert(0, size - bits.size(), is_signed ? bits.front() : '0');
        }
        return literal(keep(std::string_view(bits).substr(bits.size() - size)), width);
    }
    // Zero extension and cutting are one VHDL 'resize'; with a sign they differ, so which
    // of the two this is must hold for every value of the parameters.
    if (is_signed && from.terms != width.terms) {
        is_larger(from, width, module_.loc);
    }
    hb::ir::expr *resized = node(ir_kind::RESIZE, width, is_signed);
    resized->a = e;
    return resized;
}

// The low `width` bits of `e`, pushed down to the operands where that gives the same bits.
hb::ir::expr *lowerer::truncate(hb::ir::expr *e, const amount &width)
{
    amount from = width_of(e);
    if (from.is_same(width)) {
        return e;
    }
    if (!is_larger(from, width, module_.loc)) {
        return coerce(e, width, e->is_signed);
    }
    if (e->kind == ir_kind::BIT_VECTOR_CONST && width.is_constant()) {
        // One as wide as a parameter holds only its own bits, the first of which extends them.
        auto size = static_cast<std::size_t>(width.value);
        std::string bits(std::max(size, e->text.size()) - e->text.size(), e->text.front());
        bits += e->text;
        return literal(keep(std::string_view(bits).substr(bits.size() - size)), width);
    }
    if (e->kind == ir_kind::RESIZE) {
        amount inner = width_of(e->a);
        if (inner.is_same(width)) {
            return e->a;
        }
        return is_larger(inner, width, module_.loc) ? truncate(e->a, width)
                                                    : coerce(e->a, width, e->is_signed);
    }
    if (e->kind == ir_kind::BINARY && keeps_low_bits(e->bop)) {
        return binary(e->bop, truncate(e->a, width), truncate(e->b, width), width, e->is_signed);
    }
    if (e->kind == ir_kind::BINARY && e->bop == binary_op::SHL) {
        return binary(e->bop, truncate(e->a, width), e->b, width, e->is_signed);
    }
    if (e->kind == ir_kind::UNARY &&
        (e->uop == unary_op::LOGICAL_NOT || e->uop == unary_op::NEGATE)) {
        return unary(e->uop, truncate(e->a, width), width);
    }
    if (e->kind == ir_kind::COND) {
        hb::ir::expr *chosen = node(ir_kind::COND, width, e->is_signed);
        chosen->a = e->a;
        chosen->b = truncate(e->b, width);
        chosen->c = truncate(e->c, width);
        return chosen;
    }
    return coerce(e, width, false);
}

// '{a, b}' and '{n{a}}' are as wide as their parts together, and unsigned.
expression_type lowerer::concat_type(const expr &e)
{
    amount total = constant_amount(0);
    for (const expr *part : e.args) {
        total = add(total, self_type(*part).width);
    }
    if (e.kind == expr_kind::CONCAT) {
        return {total, false};
    }
    amount count = evaluate(*e.a);
    if (!total.is_constant()) {
        error(e.loc, "a repeated value can't have a width that depends on a parameter yet");
    }
    return {scale(count, total.value), false};
}

expression_type lowerer::self_type(const expr &e)
{
    using kind = expr_kind;
    if (e.kind == kind::NUMBER || e.kind == kind::STRING) {
        return {constant_amount(static_cast<long long>(e.bits.size())), e.is_signed};
    }
    if (e.kind == kind::FILL) {
        return {constant_amount(1), false};
    }
    if (e.kind == kind::STREAM) {
        amount total = constant_amount(0);
        for (const expr *part : e.args) {
            total = add(total, self_type(*part).width);
        }
        return {total, false};
    }
    if (e.kind == kind::CAST) { // 'is_sized': a type, which also says whether it is signed
        return {evaluate(*e.a), e.is_sized ? e.is_signed : self_type(*e.b).is_signed};
    }
    if (e.kind == kind::NAME) {
        const symbol *s = find(e.text);
        if (s && !s->is_memory) {
            return {s->width, s->is_signed};
        }
        error(e.loc, s ? std::format("'{}' is a memory; select one word of it", e.text)
                       : std::format("'{}' isn't declared", e.text));
        return {};
    }
    if (e.kind == kind::BIT_SELECT || e.kind == kind::PART_SELECT || e.kind == kind::UP_SELECT ||
        e.kind == kind::DOWN_SELECT) {
        return select_type(e);
    }
    if (e.kind == kind::CONCAT || e.kind == kind::REPLICATE) {
        return concat_type(e);
    }
    if (e.kind == kind::UNARY) {
        bool is_bit = e.text != "+" && e.text != "-" && e.text != "~";
        return is_bit ? expression_type{} : self_type(*e.a);
    }
    if (e.kind == kind::BINARY) {
        return binary_type(e);
    }
    if (e.kind == kind::TERNARY) {
        expression_type b = self_type(*e.b);
        expression_type c = self_type(*e.c);
        return {either(b.width, c.width), b.is_signed && c.is_signed};
    }
    if (e.kind == kind::SYSTEM_CALL && e.args.size() == 1) {
        if (e.text == "signed" || e.text == "unsigned") {
            return {self_type(*e.args[0]).width, e.text == "signed"};
        }
        if (e.text == "clog2") {
            return {constant_amount(32), true};
        }
    }
    if (e.kind == kind::CALL) {
        auto found = routines_.find(e.text);
        if (found != routines_.end() && found->second->is_function) {
            return return_type(*found->second);
        }
        error(e.loc, std::format("'{}' isn't a function", e.text));
        return {};
    }
    error(e.loc, std::format("'${}' isn't supported", e.text));
    return {};
}

expression_type lowerer::binary_type(const expr &e)
{
    binary_op op = binary_op::ADD;
    if (e.text == "&&" || e.text == "||" || comparison_operator(e.text, op)) {
        return {};
    }
    if (is_shift(e.text)) {
        return self_type(*e.a);
    }
    expression_type a = self_type(*e.a);
    expression_type b = self_type(*e.b);
    return {either(a.width, b.width), a.is_signed && b.is_signed};
}

// `e` in a context `width` wide and signed or not; `width` is at least its own width.
hb::ir::expr *lowerer::lower_expr(const expr &e, const amount &width, bool is_signed)
{
    using kind = expr_kind;
    switch (e.kind) {
    case kind::NUMBER:
    case kind::STRING:
        return lower_number(e, width, is_signed);
    case kind::NAME:
        return coerce(lower_name(e), width, is_signed);
    case kind::BIT_SELECT:
    case kind::PART_SELECT:
    case kind::UP_SELECT:
    case kind::DOWN_SELECT:
        return coerce(lower_select(e), width, is_signed);
    case kind::CONCAT:
        return coerce(lower_concat(e), width, is_signed);
    case kind::REPLICATE:
        return coerce(lower_replicate(e), width, is_signed);
    case kind::UNARY:
        return lower_unary(e, width, is_signed);
    case kind::BINARY:
        return lower_binary(e, width, is_signed);
    case kind::TERNARY: {
        hb::ir::expr *chosen = node(ir_kind::COND, width, is_signed);
        chosen->a = lower_condition(*e.a);
        chosen->b = lower_expr(*e.b, width, is_signed);
        chosen->c = lower_expr(*e.c, width, is_signed);
        return chosen;
    }
    case kind::SYSTEM_CALL:
        if ((e.text == "signed" || e.text == "unsigned") && e.args.size() == 1) {
            return coerce(lower_own(*e.args[0]), width, is_signed);
        }
        if (e.text == "clog2" && is_constant_expression(e)) {
            amount value = evaluate(e);
            if (value.is_constant()) {
                std::string bits;
                for (int i = 31; i >= 0; --i) {
                    bits += ((value.value >> i) & 1) != 0 ? '1' : '0';
                }
                return coerce(literal(keep(bits), constant_amount(32)), width, false);
            }
            return coerce(integer_tree(e), width, false);
        }
        if (e.text == "clog2") {
            // In a constant function its argument is only known when elaboration calls it.
            auto *call = node(ir_kind::CALL, constant_amount(32), true);
            call->text = "$clog2";
            std::vector<hb::ir::expr *> args = {lower_own(*e.args[0])};
            call->args = hb::common::make_array<hb::ir::expr *>(arena_, args);
            return coerce(call, width, false);
        }
        break;
    case kind::CALL:
        return coerce(lower_call(e), width, is_signed);
    case kind::FILL:
        return lower_fill(e, width);
    case kind::STREAM:
        return coerce(lower_stream(e), width, is_signed);
    case kind::CAST:
        return coerce(lower_cast(e), width, is_signed);
    case kind::PATTERN: // the desugaring leaves none of these
    case kind::INSIDE:
    case kind::RANGE:
    case kind::MEMBER:
        break;
    }
    self_type(e); // reports why
    return literal("0", constant_amount(1));
}

// Records the checks behind an expression's own width, where that width is what gets used.
void lowerer::order_widths(const expr &e)
{
    using kind = hb::verilog::expr_kind;
    if (e.kind == kind::UNARY && (e.text == "-" || e.text == "~" || e.text == "+")) {
        order_widths(*e.a);
        return;
    }
    binary_op op = binary_op::ADD;
    bool is_sized_by_both =
        e.kind == kind::TERNARY || (e.kind == kind::BINARY && arithmetic_operator(e.text, op));
    if (!is_sized_by_both) {
        return;
    }
    const expr &left = e.kind == kind::TERNARY ? *e.b : *e.a;
    const expr &right = e.kind == kind::TERNARY ? *e.c : *e.b;
    larger(self_type(left).width, self_type(right).width, e.loc);
    order_widths(left);
    order_widths(right);
}

hb::ir::expr *lowerer::lower_own(const expr &e)
{
    order_widths(e);
    expression_type type = self_type(e);
    return lower_expr(e, type.width, type.is_signed);
}

// A test: true when any bit is one.
hb::ir::expr *lowerer::lower_condition(const expr &e)
{
    hb::ir::expr *value = lower_own(e);
    if (width_of(value).is_same(constant_amount(1))) {
        return value;
    }
    return unary(unary_op::REDUCE_OR, value, constant_amount(1));
}

// The right side of an assignment to something `width` wide.
hb::ir::expr *lowerer::assigned_value(const expr &e, const amount &width)
{
    // Casting to the width it is assigned at anyway changes nothing.
    if (e.kind == expr_kind::CAST && self_type(e).width.is_same(width)) {
        return assigned_value(*e.b, width);
    }
    expression_type type = self_type(e);
    // Worked out at the target's width, so no width has to be compared with the others.
    if (is_low_closed(e)) {
        return lower_expr(e, width, type.is_signed);
    }
    order_widths(e);
    amount context = larger(width, type.width, e.loc);
    return truncate(lower_expr(e, context, type.is_signed), width);
}

hb::ir::expr *lowerer::literal(std::string_view bits, const amount &width)
{
    hb::ir::expr *e = node(ir_kind::BIT_VECTOR_CONST, width, false);
    e->text = bits;
    return e;
}

// x and z extend with themselves; otherwise a signed context extends the sign bit.
// A number widens by its sign when signed. An 'x' or 'z' on top carries on only in an unsized
// one: sized, it stops at the size and zeros follow.
hb::ir::expr *lowerer::lower_number(const expr &e, const amount &width, bool is_signed)
{
    if (options_.error_on_unsized && e.is_written_unsized) {
        error(e.loc, "--opt unsized=error: this number has no size");
    }
    char first = e.bits.front();
    bool is_unknown = first == 'x' || first == 'z';
    bool is_carried_on = is_signed || (is_unknown && !e.is_sized);
    if (!width.is_constant()) {
        // The width may be larger than the default's, so every bit is kept: the emitter
        // writes the number's value, at whatever width elaboration picks. A '0' on top says
        // that what is above the number is zero.
        std::string_view bits = e.bits;
        if (!is_carried_on && first != '0') {
            bits = keep("0" + std::string(bits));
        } else if (is_unknown && !is_signed &&
                   bits.find_first_not_of(first) != std::string_view::npos) {
            error(e.loc, "an unsized number with x or z above other bits can't be widened by "
                         "a parameter; give it a size");
        }
        hb::ir::expr *whole = literal(bits, width);
        whole->is_signed = is_signed;
        return whole;
    }
    auto size = static_cast<std::size_t>(width.value);
    std::string bits(e.bits);
    if (bits.size() < size) {
        bits.insert(0, size - bits.size(), is_carried_on ? first : '0');
    } else {
        bits.erase(0, bits.size() - size);
    }
    return literal(keep(bits), width);
}

// '{<<n{x}}' is x's n-bit slices in reverse order; what is left over ends up last. The slices
// are written out, so the widths must be those of the default parameters.
hb::ir::expr *lowerer::lower_stream(const expr &e)
{
    if (e.text == ">>") { // left to right: a concatenation
        return lower_concat(e);
    }
    const symbol *s =
        e.args.size() == 1 && e.args[0]->kind == expr_kind::NAME ? find(e.args[0]->text) : nullptr;
    if (!s || s->is_memory) {
        error(e.loc, "only one whole signal can be streamed for now");
        return literal("0", constant_amount(1));
    }
    hb::ir::expr *whole = lower_name(*e.args[0]);
    amount total = self_type(*e.args[0]).width;
    amount size = e.a ? evaluate(*e.a) : constant_amount(1);
    for (const amount *fixed : {&total, &size}) {
        if (!fixed->is_constant()) {
            require(hb::ir::binary_op::EQ, *fixed, constant_amount(fixed->value));
        }
    }
    if (size.value <= 0 || total.value <= 0 || total.value > 65536) {
        error(e.loc, "this stream's sizes can't be written out");
        return literal("0", constant_amount(1));
    }
    hb::ir::expr *result = nullptr;
    long long made = 0;
    for (long long low = 0; low < total.value; low += size.value) {
        long long width = std::min(size.value, total.value - low);
        hb::ir::expr *slice = node(ir_kind::SLICE, constant_amount(width), false);
        slice->a = whole;
        slice->slice_lo = static_cast<int>(low);
        slice->slice_hi = static_cast<int>(low + width - 1);
        made += width;
        result =
            result ? binary(binary_op::CONCAT, result, slice, constant_amount(made), false) : slice;
    }
    return result;
}

// As if assigned to something of the cast's width, to be read in the context around it.
hb::ir::expr *lowerer::lower_cast(const expr &e)
{
    expression_type type = self_type(e);
    hb::ir::expr *value = assigned_value(*e.b, type.width);
    // A literal is written with its own digits: at a width a parameter gives, say so.
    if (type.width.is_constant() || value->kind != ir_kind::BIT_VECTOR_CONST) {
        return value;
    }
    hb::ir::expr *resized = node(ir_kind::RESIZE, type.width, type.is_signed);
    resized->a = literal(value->text, constant_amount(static_cast<long long>(value->text.size())));
    return resized;
}

// ''0' or ''1' at whatever width the context has.
hb::ir::expr *lowerer::lower_fill(const expr &e, const amount &width)
{
    std::string_view bit = e.bits.substr(0, 1);
    // VHDL says a parameter's width in the literal itself; Verilog needs a replication.
    if (width.is_constant() || !options_.keeps_verilog) {
        long long count = std::max(width.value, 1LL);
        std::string bits(static_cast<std::size_t>(count), bit.front());
        return literal(keep(bits), width);
    }
    hb::ir::expr *value = literal(bit, constant_amount(1));
    value->kind = ir_kind::BIT_CONST;
    hb::ir::expr *fill = node(ir_kind::FILL, width, false);
    fill->a = value;
    fill->b = amount_tree(width);
    fill->width = 0; // the count above says it
    fill->width_expr = nullptr;
    return fill;
}

hb::ir::expr *lowerer::lower_name(const expr &e)
{
    symbol *s = find(e.text);
    if (s) {
        s->is_used = true;
    }
    if (!s || s->is_memory) {
        self_type(e); // reports why
        return literal("0", constant_amount(1));
    }
    if (s->is_unrolled && s->value.is_constant()) {
        return literal(number_bits(s->value.value, s->width.value), s->width);
    }
    // A counter worked out from a VHDL loop's index, or a block's constant used outside it.
    hb::ir::expr *tree = expands_ && !s->tree ? s->expansion : s->tree;
    if (tree) {
        hb::ir::expr *bits = node(ir_kind::RESIZE, s->width, s->is_signed);
        bits->a = tree;
        return bits;
    }
    hb::ir::expr *name = node(ir_kind::NAME, s->width, s->is_signed);
    name->text = s->name;
    return name;
}

hb::ir::expr *lowerer::lower_unary(const expr &e, const amount &width, bool is_signed)
{
    if (e.text == "+") {
        return lower_expr(*e.a, width, is_signed);
    }
    if (e.text == "-" || e.text == "~") {
        hb::ir::expr *operand = lower_expr(*e.a, width, is_signed);
        if (e.text == "-" && width.is_same(constant_amount(1))) {
            return operand;
        }
        if (operand->kind == ir_kind::BIT_VECTOR_CONST && width.is_constant() &&
            operand->text.find_first_of("xz") == std::string_view::npos) {
            return literal(complemented(operand->text, e.text == "-"), width);
        }
        return unary(e.text == "-" ? unary_op::NEGATE : unary_op::LOGICAL_NOT, operand, width);
    }
    amount one = constant_amount(1);
    if (e.text == "!") {
        return coerce(unary(unary_op::LOGICAL_NOT, lower_condition(*e.a), one), width, false);
    }
    bool is_inverted = e.text.starts_with('~') || e.text == "^~";
    char base = e.text.back() == '~' ? e.text.front() : e.text.back();
    hb::ir::expr *result = lower_own(*e.a);
    if (!width_of(result).is_same(one)) {
        unary_op op = unary_op::REDUCE_XOR;
        if (base == '&') {
            op = unary_op::REDUCE_AND;
        } else if (base == '|') {
            op = unary_op::REDUCE_OR;
        }
        result = unary(op, result, one);
    }
    if (is_inverted) {
        result = unary(unary_op::LOGICAL_NOT, result, one);
    }
    return coerce(result, width, false);
}

hb::ir::expr *lowerer::lower_binary(const expr &e, const amount &width, bool is_signed)
{
    binary_op op = binary_op::ADD;
    if (e.text == "&&" || e.text == "||") {
        hb::ir::expr *result =
            binary(e.text == "&&" ? binary_op::LOGICAL_AND : binary_op::LOGICAL_OR,
                   lower_condition(*e.a), lower_condition(*e.b), constant_amount(1), false);
        return coerce(result, width, false);
    }
    if (comparison_operator(e.text, op)) {
        return coerce(lower_comparison(e, op), width, false);
    }
    if (is_shift(e.text)) {
        return lower_shift(e, width, is_signed);
    }
    if (arithmetic_operator(e.text, op)) {
        return lower_arithmetic(e, op, width, is_signed);
    }
    error(e.loc, std::format("'{}' isn't supported", e.text));
    return literal("0", constant_amount(1));
}

hb::ir::expr *lowerer::lower_arithmetic(const expr &e, binary_op op, const amount &width,
                                        bool is_signed)
{
    hb::ir::expr *a = lower_expr(*e.a, width, is_signed);
    hb::ir::expr *b = lower_expr(*e.b, width, is_signed);
    if (width.is_same(constant_amount(1))) {
        if (op == binary_op::ADD || op == binary_op::SUB) {
            op = binary_op::LOGICAL_XOR;
        } else if (op == binary_op::MUL) {
            op = binary_op::LOGICAL_AND;
        } else if (op == binary_op::DIV || op == binary_op::REM) {
            error(e.loc, "dividing single bits isn't supported");
        }
    }
    return binary(op, a, b, width, is_signed);
}

hb::ir::expr *lowerer::lower_comparison(const expr &e, binary_op op)
{
    for (const expr *side : {e.a, e.b}) {
        if (side->kind == expr_kind::NUMBER &&
            side->bits.find_first_of("xz") != std::string_view::npos) {
            error(side->loc, "comparing with x or z means nothing in hardware");
        }
    }
    expression_type a = self_type(*e.a);
    expression_type b = self_type(*e.b);
    bool is_signed = a.is_signed && b.is_signed;
    amount left_width = a.width;
    amount right_width = b.width;
    // VHDL compares a signal with an integer exactly, so their widths needn't be ordered.
    bool is_literal_test = a.width.terms != b.width.terms &&
                           (is_small_literal(*e.a, is_signed) || is_small_literal(*e.b, is_signed));
    if (!is_literal_test) {
        left_width = right_width = larger(a.width, b.width, e.loc);
    }
    hb::ir::expr *left = lower_expr(*e.a, left_width, is_signed);
    hb::ir::expr *right = lower_expr(*e.b, right_width, is_signed);
    return binary(op, left, right, constant_amount(1), is_signed);
}

// The count is on its own; '>>>' keeps the sign only in a signed context.
hb::ir::expr *lowerer::lower_shift(const expr &e, const amount &width, bool is_signed)
{
    if (e.text == "**") {
        if (!is_constant_expression(*e.a) || evaluate(*e.a).value != 2) {
            error(e.loc, "'**' is only supported as '2 ** n'");
        }
        hb::ir::expr *one = coerce(literal("1", constant_amount(1)), width, false);
        return binary(binary_op::SHL, one, lower_own(*e.b), width, false);
    }
    bool is_left = e.text.starts_with("<<");
    bool is_arithmetic = e.text == ">>>" && is_signed;
    hb::ir::expr *value = lower_expr(*e.a, width, is_signed);
    binary_op op = is_left ? binary_op::SHL : binary_op::SHR;
    // Written back to Verilog or SV, '>>>' would keep the sign of a signed operand.
    if (op == binary_op::SHR && !is_arithmetic && options_.keeps_verilog) {
        op = binary_op::SHR_ZERO;
    }
    expr by = *e.b;
    by.is_written_unsized = false; // a shift amount's size never changes the result
    return binary(op, value, lower_own(by), width, is_arithmetic);
}

hb::ir::expr *lowerer::lower_concat(const expr &e)
{
    hb::ir::expr *result = nullptr;
    amount total = constant_amount(0);
    for (const expr *part : e.args) {
        if (part->kind == expr_kind::NUMBER && !part->is_sized) {
            error(part->loc, "a number in a concatenation needs a size");
        }
        if (part->kind == expr_kind::REPLICATE && e.args.size() > 1) {
            amount count = evaluate(*part->a);
            if (count.is_constant() && count.value == 0) {
                continue; // '{0{x}}' adds nothing
            }
        }
        hb::ir::expr *value = lower_own(*part);
        total = add(total, width_of(value));
        result = result ? binary(binary_op::CONCAT, result, value, total, false) : value;
    }
    return result ? result : literal("0", constant_amount(1));
}

hb::ir::expr *lowerer::lower_replicate(const expr &e)
{
    amount count = evaluate(*e.a);
    hb::ir::expr *part = lower_concat(e);
    // One that uses a parameter may be empty for the default values alone.
    bool is_placeholder = !count.is_constant();
    if ((count.value <= 0 && !is_placeholder) || count.value > 65536) {
        error(e.loc, std::format("a repeat count of {} isn't supported", count.value));
        return part;
    }
    amount width = scale(count, width_of(part).value);
    hb::ir::expr *result = node(ir_kind::REPLICATE, width, false);
    result->a = part;
    result->replicate_count = static_cast<int>(count.value);
    if (!count.is_constant()) {
        result->b = amount_tree(count);
    }
    return result;
}

} // namespace hb::verilog
