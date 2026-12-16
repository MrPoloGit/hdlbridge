// desugar_types.cpp - SystemVerilog types as widths, ranges and field offsets.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/desugarer.hpp"

#include <algorithm>
#include <format>
#include <ranges>

namespace hb::verilog
{

namespace
{

bool is_zero(const expr *e)
{
    return e && e->kind == expr_kind::NUMBER && e->bits.find('1') == std::string_view::npos;
}

} // namespace

expr *desugarer::node(hb::common::arena &arena, expr_kind kind, location loc)
{
    auto *e = arena.make<expr>();
    e->kind = kind;
    e->loc = loc;
    return e;
}

expr *desugarer::number(long long value, location loc)
{
    expr *e = node(arena_, expr_kind::NUMBER, loc);
    std::string bits;
    for (int i = 31; i >= 0; --i) {
        bits += ((value >> i) & 1) != 0 ? '1' : '0';
    }
    e->bits = keep(bits);
    e->is_signed = true;
    return e;
}

expr *desugarer::name_of(std::string_view text, location loc)
{
    expr *e = node(arena_, expr_kind::NAME, loc);
    e->text = text;
    return e;
}

expr *desugarer::binary(std::string_view op, expr *a, expr *b)
{
    if (expr *simpler = folded(op, a, b)) {
        return simpler;
    }
    expr *e = node(arena_, expr_kind::BINARY, a->loc);
    e->text = op;
    e->a = a;
    e->b = b;
    return e;
}

// Widths and offsets stay readable: '(N - 1) - 0 + 1' is 'N'. Only a number or an operation is
// left alone by '+ 0', since a bare signal would lose the 32 bits the number gave it.
expr *desugarer::folded(std::string_view op, expr *a, expr *b)
{
    std::optional<long long> x = constant_of(a);
    std::optional<long long> y = constant_of(b);
    if (x && y && (op == "+" || op == "-" || op == "*")) {
        long long made = *x * *y;
        if (op != "*") {
            made = op == "+" ? *x + *y : *x - *y;
        }
        return made >= 0 ? number(made, a->loc) : nullptr;
    }
    auto is_whole = [](const expr *e) {
        return e->kind == expr_kind::BINARY || e->kind == expr_kind::NUMBER;
    };
    if (y && *y == 0 && (op == "+" || op == "-") && is_whole(a)) {
        return a;
    }
    if (x && *x == 0 && op == "+" && is_whole(b)) {
        return b;
    }
    bool cancels = (op == "+" || op == "-") && y && a->kind == expr_kind::BINARY &&
                   a->text == (op == "+" ? "-" : "+") && constant_of(a->b) == y;
    return cancels ? a->a : nullptr;
}

std::optional<long long> desugarer::constant_of(const expr *e)
{
    if (e->kind != expr_kind::NUMBER || e->bits.size() > 62 ||
        e->bits.find_first_of("xz") != std::string_view::npos ||
        (e->is_signed && e->bits.front() == '1')) {
        return std::nullopt;
    }
    long long value = 0;
    for (char bit : e->bits) {
        value = value * 2 + (bit == '1' ? 1 : 0);
    }
    return value;
}

expr *desugarer::sum(expr *a, expr *b)
{
    if (!a || !b) {
        return a ? a : b;
    }
    return binary("+", a, b);
}

type_info *desugarer::make_type(type_info::shape kind)
{
    types_.push_back(std::make_unique<type_info>());
    types_.back()->kind = kind;
    return types_.back().get();
}

const type_info *desugarer::bits_type(expr *width, bool is_signed)
{
    type_info *t = make_type(type_info::shape::VECTOR);
    t->width = width;
    t->is_signed = is_signed;
    return t;
}

// '[0:N]' numbers from its most significant element, '[N:0]' from its least.
bool desugarer::is_ascending(const expr *left, const expr *right)
{
    return is_zero(left) && !is_zero(right);
}

const type_info *desugarer::packed_array(const type_info *element, const range &r)
{
    type_info *t = make_type(type_info::shape::ARRAY);
    t->element = element;
    t->left = value(r.msb);
    t->right = value(r.lsb);
    expr *first = is_ascending(t->left, t->right) ? t->right : t->left;
    expr *last = first == t->left ? t->right : t->left;
    expr *one = number(1, r.msb->loc);
    expr *count =
        is_zero(last) ? binary("+", first, one) : binary("+", binary("-", first, last), one);
    t->width = binary("*", count, element->width);
    return t;
}

// The range a signal or parameter of this type is declared with; none for a single bit.
range desugarer::declared_range(const type_info &t, location loc)
{
    if (t.kind == type_info::shape::VECTOR && t.msb) {
        return {t.msb, t.lsb};
    }
    bool is_one = t.width && t.width->kind == expr_kind::NUMBER &&
                  t.width->bits.find('1') == t.width->bits.size() - 1;
    if (!t.width || is_one) {
        return {};
    }
    return {binary("-", t.width, number(1, loc)), number(0, loc)};
}

// The type without any dimensions written after it.
const type_info *desugarer::base_type(const type_ref &t)
{
    switch (t.kind) {
    case type_kind::STRUCT:
        return struct_type(t);
    case type_kind::ENUM:
        return enum_type(t, &imported_);
    case type_kind::ATOM: {
        type_info *made = make_type(type_info::shape::VECTOR);
        made->width = number(t.atom_width, t.loc);
        made->is_signed = t.is_signed;
        made->is_integer = t.atom_width == 32;
        return made;
    }
    case type_kind::NAMED: {
        const entry *found = find(t.name, t.package, t.loc);
        if (!found || !found->is_type || !found->type) {
            error(t.loc, std::format("'{}' isn't a type", t.name));
            return bits_type(number(1, t.loc), false);
        }
        return found->type;
    }
    case type_kind::BITS:
        break;
    }
    return bits_type(number(1, t.loc), t.is_signed);
}

const type_info *desugarer::type_of_ref(const type_ref &t)
{
    std::span<range> dims = t.dims;
    const type_info *type = nullptr;
    if (t.kind == type_kind::BITS && !dims.empty()) {
        // The last dimension is the vector's own; those before it count its copies.
        type_info *vector = make_type(type_info::shape::VECTOR);
        vector->msb = value(dims.back().msb);
        vector->lsb = value(dims.back().lsb);
        vector->width = binary("+", binary("-", vector->msb, vector->lsb), number(1, t.loc));
        vector->is_signed = t.is_signed && dims.size() == 1;
        type = vector;
        dims = dims.first(dims.size() - 1);
    } else {
        type = base_type(t);
    }
    for (const range &r : std::views::reverse(dims)) {
        type = packed_array(type, r);
    }
    return type;
}

const type_info *desugarer::struct_type(const type_ref &t)
{
    type_info *made = make_type(type_info::shape::STRUCT);
    made->is_signed = t.is_signed;
    for (const struct_field &f : t.fields) {
        made->fields.push_back({f.name, type_of_ref(*f.type), nullptr});
    }
    expr *above = nullptr;
    for (type_field &f : std::views::reverse(made->fields)) {
        f.offset = above;
        above = sum(above, f.type->width);
    }
    made->width = above ? above : number(1, t.loc);
    return made;
}

// Each name becomes a constant of the base type, one more than the one before unless it says.
const type_info *desugarer::enum_type(const type_ref &t, std::vector<item> *out)
{
    const type_info *base = nullptr;
    if (t.base) {
        base = type_of_ref(*t.base);
    } else {
        type_info *made = make_type(type_info::shape::VECTOR);
        made->width = number(32, t.loc);
        made->is_signed = true;
        made->is_integer = true;
        base = made;
    }
    expr *previous = nullptr;
    for (const enum_member &m : t.members) {
        expr *given = nullptr;
        if (m.value) {
            given = value(m.value);
        } else {
            given = previous ? binary("+", previous, number(1, m.loc)) : number(0, m.loc);
        }
        previous = given;
        auto *p = arena_.make<parameter>();
        p->name = m.name;
        p->loc = m.loc;
        p->is_local = true;
        p->is_integer = base->is_integer;
        p->is_signed = base->is_signed;
        if (!base->is_integer) {
            p->packed = declared_range(*base, m.loc);
            if (!p->packed.msb) {
                p->packed = {number(0, m.loc), number(0, m.loc)};
            }
        }
        p->value = given;
        item declared;
        declared.kind = item_kind::PARAMETER;
        declared.loc = m.loc;
        declared.param = p;
        out->push_back(declared);
        add_name(m.name, {base, given}, m.loc);
    }
    return base;
}

} // namespace hb::verilog
