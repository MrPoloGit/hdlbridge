// verilog_expr.cpp - rewrites expressions into what Verilog-2005 can say.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <charconv>
#include <format>

#include "common/arena.hpp"
#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"

namespace hb::ir
{

using hb::common::case_insensitive_equal;
using hb::common::make_array;

namespace
{

type bit_type(int width)
{
    type t;
    t.width = width;
    t.is_vector = width > 1;
    return t;
}

bool is_comparison(binary_op op)
{
    return op == binary_op::EQ || op == binary_op::NEQ || op == binary_op::LT ||
           op == binary_op::LTE || op == binary_op::GT || op == binary_op::GTE;
}

std::optional<long long> number(const expr *e)
{
    long long value = 0;
    if (e && e->kind == expr_kind::INT_CONST &&
        std::from_chars(e->text.data(), e->text.data() + e->text.size(), value).ec == std::errc{}) {
        return value;
    }
    return std::nullopt;
}

} // namespace

std::optional<type> verilog_lowerer::type_of(const expr *e)
{
    if (!e) {
        return std::nullopt;
    }
    switch (e->kind) {
    case expr_kind::NAME: {
        if (const bound_name *bound = lookup(e->text)) {
            return bound->kind;
        }
        auto literal = literal_index_.find(key(e->text));
        return literal == literal_index_.end()
                   ? std::nullopt
                   : std::optional<type>(literals_[literal->second].kind);
    }
    case expr_kind::FIELD: {
        std::optional<type> record = type_of(e->a);
        const record_type *layout = record ? find_record(record->record_type_name) : nullptr;
        position offset;
        const type *kind = nullptr;
        if (layout && field_layout(*layout, e->text, offset, kind)) {
            return *kind;
        }
        return std::nullopt;
    }
    case expr_kind::INDEX: {
        std::optional<type> base = type_of(e->a);
        if (base && base->array_depth > 0) {
            base->array_depth = 0;
            return base;
        }
        return base ? std::optional<type>(bit_type(1)) : std::nullopt;
    }
    case expr_kind::SLICE:
        if (!e->slice_hi_expr && !e->indexed_width) {
            type t = bit_type(e->slice_hi - e->slice_lo + 1);
            t.low = e->slice_lo;
            return t;
        }
        return std::nullopt;
    case expr_kind::CALL: {
        auto it = functions_.find(key(e->text));
        return it == functions_.end() ? std::nullopt : std::optional<type>(it->second->return_type);
    }
    case expr_kind::COND:
        return type_of(e->b);
    case expr_kind::BIT_CONST:
        return bit_type(1);
    case expr_kind::BIT_VECTOR_CONST:
        return bit_type(static_cast<int>(e->text.size()));
    case expr_kind::UNARY:
        return e->uop == unary_op::LOGICAL_NOT || e->uop == unary_op::NEGATE
                   ? type_of(e->a)
                   : std::optional<type>(bit_type(1));
    case expr_kind::BINARY:
        if (is_comparison(e->bop)) {
            return bit_type(1);
        }
        if (e->bop == binary_op::CONCAT) {
            return std::nullopt;
        }
        return type_of(e->a) ? type_of(e->a) : type_of(e->b);
    case expr_kind::SIGNED_CAST: {
        std::optional<type> inner = type_of(e->a);
        if (inner) {
            inner->is_signed = true;
        }
        return inner;
    }
    default:
        return std::nullopt;
    }
}

// Whether `e` names an array that Verilog holds as one vector.
bool verilog_lowerer::is_packed(const expr *e)
{
    if (e->kind == expr_kind::NAME) {
        const bound_name *bound = lookup(e->text);
        return bound && bound->packed;
    }
    if (e->kind == expr_kind::FIELD) {
        std::optional<type> kind = type_of(e);
        return kind && kind->array_depth > 0;
    }
    return false;
}

// The width Verilog gives `e` on its own, when every operand's is known.
std::optional<long long> verilog_lowerer::known_width(const expr *e)
{
    auto widest = [&](const expr *a, const expr *b) -> std::optional<long long> {
        std::optional<long long> wa = known_width(a);
        std::optional<long long> wb = known_width(b);
        return wa && wb ? std::optional<long long>(std::max(*wa, *wb)) : std::nullopt;
    };
    switch (e->kind) {
    case expr_kind::BIT_CONST:
        return 1;
    case expr_kind::INT_CONST:
        return 32;
    case expr_kind::BIT_VECTOR_CONST:
        return static_cast<long long>(e->text.size());
    case expr_kind::FILL:
        return e->width > 0 ? std::optional<long long>(e->width) : std::nullopt;
    case expr_kind::NAME:
        return name_width(e);
    case expr_kind::SLICE:
        if (e->slice_hi_expr) {
            return std::nullopt;
        }
        return e->indexed_width > 0 ? e->indexed_width : e->slice_hi - e->slice_lo + 1;
    case expr_kind::INDEX:
        return index_width(e);
    case expr_kind::REPLICATE: {
        std::optional<long long> inner = known_width(e->a);
        return inner ? std::optional<long long>(*inner * e->replicate_count) : std::nullopt;
    }
    case expr_kind::UNARY:
        if (e->uop == unary_op::LOGICAL_NOT || e->uop == unary_op::NEGATE) {
            return known_width(e->a);
        }
        return 1;
    case expr_kind::SIGNED_CAST:
        return known_width(e->a);
    case expr_kind::COND:
        return widest(e->b, e->c);
    case expr_kind::CALL:
        return call_width(e);
    case expr_kind::BINARY:
        if (e->bop == binary_op::CONCAT) {
            std::optional<long long> a = known_width(e->a);
            std::optional<long long> b = known_width(e->b);
            return a && b ? std::optional<long long>(*a + *b) : std::nullopt;
        }
        if (is_comparison(e->bop)) {
            return 1;
        }
        if (e->bop == binary_op::SHL || e->bop == binary_op::SHR || e->bop == binary_op::SHR_ZERO ||
            e->bop == binary_op::POW) {
            return known_width(e->a);
        }
        return widest(e->a, e->b);
    default:
        return std::nullopt;
    }
}

std::optional<long long> verilog_lowerer::name_width(const expr *e)
{
    std::optional<type> kind = type_of(e);
    if (!kind || kind->array_depth > 0 || !kind->record_type_name.empty() || kind->is_string ||
        kind->width_hi_expr || !kind->width_expr.empty()) {
        return std::nullopt;
    }
    if (kind->is_char) {
        return 8;
    }
    return kind->width == 0 ? 32 : kind->width; // no width of its own: an 'integer'
}

std::optional<long long> verilog_lowerer::index_width(const expr *e)
{
    const bound_name *bound = e->a->kind == expr_kind::NAME ? lookup(e->a->text) : nullptr;
    if (!bound || bound->packed || bound->kind.array_depth == 0) {
        return 1;
    }
    type word = bound->kind;
    word.array_depth = 0;
    std::optional<position> width = type_width(word, true);
    return width && !width->symbolic ? std::optional<long long>(width->constant) : std::nullopt;
}

std::optional<long long> verilog_lowerer::call_width(const expr *e)
{
    auto user = functions_.find(key(e->text));
    const type *result = user != functions_.end() ? &user->second->return_type : nullptr;
    const function *helper = find_helper(e->text);
    result = helper ? &helper->return_type : result;
    std::optional<position> width = result ? type_width(*result, true) : std::nullopt;
    return width && !width->symbolic ? std::optional<long long>(width->constant) : std::nullopt;
}

// The width of `e` as a position: a number, or an expression of generics.
std::optional<position> verilog_lowerer::symbolic_width(expr *e)
{
    if (std::optional<long long> width = known_width(e)) {
        return position{*width, nullptr};
    }
    switch (e->kind) {
    case expr_kind::SLICE:
        if (e->slice_hi_expr && e->slice_lo_expr) {
            return position{1, binary(binary_op::SUB, e->slice_hi_expr, e->slice_lo_expr)};
        }
        return std::nullopt;
    case expr_kind::SIGNED_CAST:
        return symbolic_width(e->a);
    case expr_kind::CALL: {
        const function *helper = find_helper(e->text);
        return helper ? type_width(helper->return_type, true) : std::nullopt;
    }
    case expr_kind::BINARY: {
        if (e->bop != binary_op::CONCAT) {
            return std::nullopt;
        }
        std::optional<position> a = symbolic_width(e->a);
        std::optional<position> b = symbolic_width(e->b);
        return a && b ? std::optional<position>(plus(*a, *b)) : std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

// Whether `e` has the same value wherever it is placed: Verilog sizes it by itself, and an
// operator such as '+' is not, for it takes the width of what surrounds it.
bool verilog_lowerer::is_self_determined(const expr *e)
{
    switch (e->kind) {
    case expr_kind::NAME:
    case expr_kind::BIT_CONST:
    case expr_kind::BIT_VECTOR_CONST:
    case expr_kind::INT_CONST:
    case expr_kind::FILL:
    case expr_kind::SLICE:
    case expr_kind::INDEX:
    case expr_kind::SIGNED_CAST:
    case expr_kind::CALL:
    case expr_kind::REPLICATE:
        return true;
    case expr_kind::BINARY:
        return e->bop == binary_op::CONCAT || is_comparison(e->bop);
    case expr_kind::UNARY:
        return e->uop != unary_op::LOGICAL_NOT && e->uop != unary_op::NEGATE;
    default:
        return false;
    }
}

// Whether a bare number or a genvar leaves the value without a width of its own, which Verilog
// refuses inside a concatenation.
bool verilog_lowerer::has_no_size(const expr *e) const
{
    if (!e) {
        return false;
    }
    switch (e->kind) {
    case expr_kind::INT_CONST:
        return true;
    case expr_kind::NAME:
        return genvars_.contains(key(e->text));
    case expr_kind::UNARY:
    case expr_kind::SIGNED_CAST:
        return has_no_size(e->a);
    case expr_kind::COND:
        return has_no_size(e->b) || has_no_size(e->c);
    case expr_kind::BINARY:
        if (e->bop == binary_op::CONCAT || is_comparison(e->bop)) {
            return false;
        }
        if (e->bop == binary_op::SHL || e->bop == binary_op::SHR || e->bop == binary_op::SHR_ZERO ||
            e->bop == binary_op::POW) {
            return has_no_size(e->a); // the amount doesn't set the width
        }
        return has_no_size(e->a) || has_no_size(e->b);
    default:
        return false;
    }
}

// Whether Verilog reads `e`, as it will be written, as a signed number.
bool verilog_lowerer::is_signed_value(const expr *e)
{
    switch (e->kind) {
    case expr_kind::NAME: {
        const bound_name *bound = lookup(e->text);
        return bound && bound->kind.is_signed && bound->kind.array_depth == 0;
    }
    case expr_kind::INT_CONST:
    case expr_kind::SIGNED_CAST:
        return true;
    case expr_kind::UNARY:
        return (e->uop == unary_op::LOGICAL_NOT || e->uop == unary_op::NEGATE) &&
               is_signed_value(e->a);
    case expr_kind::BINARY:
        if (is_comparison(e->bop) || e->bop == binary_op::CONCAT) {
            return false;
        }
        if (e->bop == binary_op::SHL || e->bop == binary_op::SHR || e->bop == binary_op::SHR_ZERO ||
            e->bop == binary_op::POW) {
            return is_signed_value(e->a);
        }
        return is_signed_value(e->a) && is_signed_value(e->b);
    case expr_kind::COND:
        return is_signed_value(e->b) && is_signed_value(e->c);
    case expr_kind::INDEX: {
        const expr *base = e->a;
        const bound_name *bound = base->kind == expr_kind::NAME ? lookup(base->text) : nullptr;
        return bound && bound->kind.array_depth > 0 && bound->kind.is_signed;
    }
    case expr_kind::CALL: {
        auto it = functions_.find(key(e->text));
        return it != functions_.end() ? it->second->return_type.is_signed
                                      : signed_helpers_.contains(e->text);
    }
    default:
        return false;
    }
}

expr *verilog_lowerer::wrap_signed(expr *value, const type &t)
{
    if (!t.is_signed || lvalue_ || place_depth_ > 0) {
        return value;
    }
    expr *cast = make(expr_kind::SIGNED_CAST);
    cast->a = value;
    return cast;
}

expr *verilog_lowerer::fill_of(expr &e, const type *expected)
{
    if (e.width > 0 || e.b || !expected) {
        return &e;
    }
    std::optional<position> width = type_width(*expected, true);
    if (!width) {
        return &e;
    }
    expr *node = make(expr_kind::FILL);
    *node = e;
    if (width->symbolic) {
        node->b = position_expr(*width);
    } else {
        node->width = static_cast<int>(width->constant);
    }
    return node;
}

// `value` made exactly as wide as `t`, which a concatenation or an argument needs.
expr *verilog_lowerer::sized(expr *value, const type &t)
{
    std::optional<position> width = type_width(t, true);
    if (!width) {
        return value;
    }
    if (value->kind == expr_kind::FILL) {
        return fill_of(*value, &t);
    }
    if (!width->symbolic) {
        std::optional<long long> have = known_width(value);
        if (have && *have == width->constant && value->kind != expr_kind::INT_CONST) {
            return value;
        }
        std::optional<long long> literal = number(value);
        if (literal && width->constant <= 62) {
            expr *bits = make(expr_kind::BIT_VECTOR_CONST);
            std::string digits(static_cast<std::size_t>(width->constant), '0');
            auto pattern = static_cast<unsigned long long>(*literal);
            for (long long i = 0; i < width->constant; ++i) {
                digits[static_cast<std::size_t>(width->constant - 1 - i)] =
                    ((pattern >> i) & 1U) != 0 ? '1' : '0';
            }
            bits->text = store(digits);
            return bits;
        }
        return make_cast(cast_width{static_cast<int>(width->constant), false, {}, nullptr}, value);
    }
    return make_cast(cast_width{0, false, {}, position_expr(*width)}, value);
}

expr *verilog_lowerer::copy_with_children(const expr &e)
{
    expr *node = make(e.kind);
    *node = e;
    return node;
}

expr *verilog_lowerer::lower_field(expr &e)
{
    std::optional<type> record = type_of(e.a);
    const record_type *layout = record ? find_record(record->record_type_name) : nullptr;
    position offset;
    const type *kind = nullptr;
    if (!layout || !field_layout(*layout, e.text, offset, kind)) {
        fail(std::format("the record behind field '{}' is not known", e.text));
        return &e;
    }
    std::optional<position> width = type_width(*kind, true);
    ++place_depth_;
    expr *base = rewrite(e.a, nullptr);
    --place_depth_;
    if (!width) {
        return base;
    }
    window outer = as_window(base);
    expr *out = make_window(outer.inner, plus(outer.low, offset), *width);
    return wrap_signed(out, *kind);
}

expr *verilog_lowerer::lower_index(expr &e)
{
    std::optional<type> base_type = type_of(e.a);
    bool array = base_type && base_type->array_depth > 0;
    ++place_depth_;
    expr *base = rewrite(e.a, nullptr);
    --place_depth_;
    int saved_depth = std::exchange(place_depth_, 0);
    bool saved_lvalue = std::exchange(lvalue_, false);
    expr *index = rewrite(e.b, nullptr);
    place_depth_ = saved_depth;
    lvalue_ = saved_lvalue;
    if (array && is_packed(e.a)) {
        type element = *base_type;
        element.array_depth = 0;
        std::optional<position> width = type_width(element, true);
        std::optional<position> at = array_offset(*base_type, index);
        if (!width || !at) {
            return base;
        }
        window outer = as_window(base);
        return wrap_signed(make_window(outer.inner, plus(outer.low, *at), *width), element);
    }
    if (!array && windows_.contains(base) && base_type) {
        // A bit of a record field: counted from the field's own low bound.
        window outer = as_window(base);
        position bit = plus(plus(outer.low, from_expr(index)), position{-base_type->low, nullptr});
        return make_window(outer.inner, bit, position{1, nullptr});
    }
    expr *node = copy_with_children(e);
    node->a = base;
    node->b = index;
    return node;
}

expr *verilog_lowerer::lower_slice(expr &e)
{
    std::optional<type> base_type = type_of(e.a);
    ++place_depth_;
    expr *base = rewrite(e.a, nullptr);
    --place_depth_;
    int saved_depth = std::exchange(place_depth_, 0);
    bool saved_lvalue = std::exchange(lvalue_, false);
    expr *hi_expr = e.slice_hi_expr ? rewrite(e.slice_hi_expr, nullptr) : nullptr;
    expr *lo_expr = e.slice_lo_expr ? rewrite(e.slice_lo_expr, nullptr) : nullptr;
    place_depth_ = saved_depth;
    lvalue_ = saved_lvalue;
    if (windows_.contains(base) && base_type) {
        window outer = as_window(base);
        position hi = hi_expr ? from_expr(hi_expr) : position{e.slice_hi, nullptr};
        position lo = lo_expr ? from_expr(lo_expr) : position{e.slice_lo, nullptr};
        position low = plus(plus(outer.low, lo), position{-base_type->low, nullptr});
        position width = plus(plus(hi, scaled(lo, -1)), position{1, nullptr});
        return make_window(outer.inner, low, width);
    }
    expr *node = copy_with_children(e);
    node->a = base;
    node->slice_hi_expr = hi_expr;
    node->slice_lo_expr = lo_expr;
    if (e.indexed_width_expr) {
        node->indexed_width_expr = rewrite(e.indexed_width_expr, nullptr);
    }
    return node;
}

// The value an aggregate gives to one field or element, named `key`, at position `i`.
expr *verilog_lowerer::pattern_value(expr &e, const type &kind, std::size_t i,
                                     const std::string &key)
{
    expr *found = nullptr;
    if (e.keys.empty()) {
        found = i < e.args.size() ? e.args[i] : nullptr;
    }
    for (std::size_t k = 0; k < e.keys.size(); ++k) {
        bool others = e.keys[k] == nullptr;
        bool match =
            !others &&
            ((e.keys[k]->kind == expr_kind::NAME && case_insensitive_equal(e.keys[k]->text, key)) ||
             (e.keys[k]->kind == expr_kind::INT_CONST && e.keys[k]->text == key));
        if (match || (others && !found)) {
            found = e.args[k];
            if (match) {
                break;
            }
        }
    }
    if (!found) {
        fail(std::format("the aggregate gives no value for '{}'", key));
        return int_const(0);
    }
    if (found->kind == expr_kind::PATTERN) {
        return lower_pattern(*found, kind);
    }
    return sized(rewrite(found, &kind), kind);
}

// '(others => bit)' over a vector, whose width may depend on a generic.
expr *verilog_lowerer::pattern_replicate(expr &e, const type &expected)
{
    std::optional<position> width = type_width(expected, true);
    if (!width) {
        return &e;
    }
    expr *repeat = make(expr_kind::REPLICATE);
    repeat->a = rewrite(e.args[0], nullptr);
    if (width->symbolic) {
        repeat->b = position_expr(*width);
    } else {
        repeat->replicate_count = static_cast<int>(width->constant);
    }
    return repeat;
}

// The packed value of an aggregate: a record's fields, or an array's elements, most significant
// first.
expr *verilog_lowerer::lower_pattern(expr &e, const type &expected)
{
    std::vector<expr *> pieces; // most significant first
    if (!expected.record_type_name.empty()) {
        const record_type *record = find_record(expected.record_type_name);
        if (!record) {
            fail(std::format("unknown record type '{}'", expected.record_type_name));
            return &e;
        }
        for (std::size_t i = record->fields.size(); i-- > 0;) {
            pieces.push_back(
                pattern_value(e, record->fields[i].kind, i, std::string(record->fields[i].name)));
        }
    } else if (expected.array_depth > 0) {
        type element = expected;
        element.array_depth = 0;
        bool all_default = e.keys.size() == 1 && e.keys[0] == nullptr;
        for (int p = 0; p < expected.array_depth; ++p) {
            int index =
                expected.array_descending ? expected.array_left - p : expected.array_left + p;
            pieces.push_back(
                pattern_value(e, element, static_cast<std::size_t>(p), std::to_string(index)));
            if (all_default) {
                break;
            }
        }
        if (all_default && expected.array_depth > 1) {
            expr *repeat = make(expr_kind::REPLICATE);
            repeat->replicate_count = expected.array_depth;
            repeat->a = pieces[0];
            return repeat;
        }
    } else if (e.keys.size() == 1 && !e.keys[0] && e.args.size() == 1) {
        return pattern_replicate(e, expected);
    } else {
        fail("an aggregate of a type Verilog output cannot pack");
        return &e;
    }
    if (pieces.empty()) {
        return &e;
    }
    expr *out = pieces[0];
    for (std::size_t i = 1; i < pieces.size(); ++i) {
        out = binary(binary_op::CONCAT, out, pieces[i]);
    }
    return out;
}

expr *verilog_lowerer::lower_record_construct(expr &e, const type *expected)
{
    const record_type *record = expected ? find_record(expected->record_type_name) : nullptr;
    if (!record) {
        fail("a record value whose type is not known");
        return &e;
    }
    expr pattern = e;
    std::vector<expr *> keys;
    for (std::string_view field : e.field_names) {
        keys.push_back(name_ref(field));
    }
    pattern.kind = expr_kind::PATTERN;
    pattern.keys = make_array<expr *>(arena_, keys);
    return lower_pattern(pattern, *expected);
}

expr *verilog_lowerer::rewrite_aggregate(expr &e, const type *expected)
{
    // Where the context gives no type, the lowering named the record.
    type named;
    named.record_type_name = e.text;
    if ((!expected || (expected->record_type_name.empty() && expected->array_depth == 0)) &&
        !e.text.empty()) {
        expected = &named;
    }
    if (e.kind == expr_kind::RECORD_CONSTRUCT) {
        return lower_record_construct(e, expected);
    }
    if (!expected) {
        fail("an aggregate whose type is not known");
        return &e;
    }
    return lower_pattern(e, *expected);
}

expr *verilog_lowerer::unsigned_of(expr *value)
{
    expr *cast = make(expr_kind::CALL);
    cast->text = "$unsigned";
    cast->args = make_array<expr *>(arena_, std::vector<expr *>{value});
    return cast;
}

// Verilog reads these operators' signedness off the operands; the IR records it on the operator.
void verilog_lowerer::match_signedness(expr &node)
{
    if (node.is_signed) {
        for (expr **side : {&node.a, &node.b}) {
            if (!is_signed_value(*side)) {
                *side = signed_of(*side);
            }
        }
    } else if (m_.is_case_sensitive && is_signed_value(node.a) && is_signed_value(node.b)) {
        // Only Verilog input (case-sensitive) records "unsigned" reliably: '$unsigned' was there.
        node.a = unsigned_of(node.a);
    }
}

// Does `e` keep a sign that unsigned surroundings would take away: '>>>', or signed '/' or '%'?
bool verilog_lowerer::keeps_sign(const expr *e) const
{
    if (e->kind == expr_kind::UNARY) {
        return keeps_sign(e->a);
    }
    if (e->kind == expr_kind::COND) {
        return keeps_sign(e->b) || keeps_sign(e->c);
    }
    if (e->kind != expr_kind::BINARY || e->bop == binary_op::CONCAT || is_comparison(e->bop)) {
        return false;
    }
    if (e->bop == binary_op::SHR || e->bop == binary_op::DIV || e->bop == binary_op::REM) {
        if (e->is_signed) {
            return true;
        }
    }
    return keeps_sign(e->a) || (e->bop != binary_op::SHL && keeps_sign(e->b));
}

// Beside an unsigned operand such a value needs the '$unsigned(..)' its source had: without it,
// the whole expression's unsignedness reaches inside and the sign is lost.
void verilog_lowerer::isolate_sign(expr *&a, expr *&b)
{
    if (!m_.is_case_sensitive || (is_signed_value(a) && is_signed_value(b))) {
        return;
    }
    for (expr **side : {&a, &b}) {
        if (is_signed_value(*side) && keeps_sign(*side)) {
            *side = unsigned_of(*side);
        }
    }
}

expr *verilog_lowerer::rewrite_binary(expr &e, const type *expected)
{
    expr *node = copy_with_children(e);
    std::optional<type> left;
    std::optional<type> right;
    const type *left_expected = expected;
    const type *right_expected = expected;
    if (is_comparison(e.bop)) {
        left = type_of(e.b);
        right = type_of(e.a);
        left_expected = left ? &*left : nullptr;
        right_expected = right ? &*right : nullptr;
    } else if (e.bop == binary_op::CONCAT || e.bop == binary_op::POW || e.bop == binary_op::SHL ||
               e.bop == binary_op::SHR || e.bop == binary_op::SHR_ZERO) {
        right_expected = nullptr;
        left_expected = e.bop == binary_op::CONCAT || e.bop == binary_op::POW ? nullptr : expected;
    }
    node->a = rewrite(e.a, left_expected);
    node->b = rewrite(e.b, right_expected);
    if (e.bop == binary_op::SHL || e.bop == binary_op::SHR || e.bop == binary_op::SHR_ZERO) {
        node->b = spell_out_extension(node->b, 32); // a shift amount is sized on its own
    }
    if (e.bop == binary_op::SHR && e.is_signed && !is_signed_value(node->a)) {
        node->a = signed_of(node->a); // else '>>>' fills with zeros
    }
    if (is_comparison(e.bop) || e.bop == binary_op::DIV || e.bop == binary_op::REM) {
        match_signedness(*node);
    }
    if (e.bop != binary_op::CONCAT && e.bop != binary_op::SHL && e.bop != binary_op::SHR &&
        e.bop != binary_op::SHR_ZERO && e.bop != binary_op::POW) {
        isolate_sign(node->a, node->b);
    }
    return node;
}

expr *verilog_lowerer::rewrite_call(expr &e)
{
    if (e.text == "$bits" && e.args.size() == 1) {
        // Verilog-2005 has no '$bits': the width of the operand says the same.
        std::optional<type> kind = type_of(e.args[0]);
        std::optional<position> width = kind ? type_width(*kind, true) : std::nullopt;
        if (!width) {
            width = symbolic_width(rewrite(e.args[0], nullptr));
        }
        if (width) {
            return position_expr(*width);
        }
        fail("the width of an operand of '$bits' is not known");
        return &e;
    }
    expr *node = copy_with_children(e);
    auto it = functions_.find(key(e.text));
    std::vector<expr *> args;
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        const type *param = it != functions_.end() && i < it->second->params.size()
                                ? &it->second->params[i].kind
                                : nullptr;
        args.push_back(rewrite(e.args[i], param));
    }
    if (args.empty() && padded_.contains(key(e.text))) {
        args.push_back(make(expr_kind::BIT_CONST));
        args.back()->text = "0";
    }
    node->args = make_array<expr *>(arena_, args);
    return node;
}

expr *verilog_lowerer::rewrite(expr *e, const type *expected)
{
    if (!e) {
        return nullptr;
    }
    switch (e->kind) {
    case expr_kind::NAME:
        if (place_depth_ == 0 && !split_inout_.empty() && split_inout_.contains(key(e->text))) {
            fail(std::format("the 'inout' port '{}' is used whole, which cannot be done once it is "
                             "split into ports: use its fields or elements",
                             e->text));
        }
        if (!lookup(e->text) && literal_index_.contains(key(e->text))) {
            literals_used_.insert(key(e->text));
        }
        return e;
    case expr_kind::FILL:
        return fill_of(*e, expected);
    case expr_kind::FIELD:
        return lower_field(*e);
    case expr_kind::INDEX:
        return lower_index(*e);
    case expr_kind::SLICE:
        return lower_slice(*e);
    case expr_kind::SIZE_CAST:
        return lower_size_cast(*e);
    case expr_kind::PATTERN:
    case expr_kind::RECORD_CONSTRUCT:
        return rewrite_aggregate(*e, expected);
    case expr_kind::RESIZE:
        return lower_resize(*e);
    case expr_kind::UNARY: {
        expr *node = copy_with_children(*e);
        bool keeps_type = e->uop == unary_op::LOGICAL_NOT || e->uop == unary_op::NEGATE;
        node->a = rewrite(e->a, keeps_type ? expected : nullptr);
        return node;
    }
    case expr_kind::BINARY:
        return rewrite_binary(*e, expected);
    case expr_kind::COND: {
        expr *node = copy_with_children(*e);
        node->a = rewrite(e->a, nullptr);
        node->b = rewrite(e->b, expected);
        node->c = rewrite(e->c, expected);
        isolate_sign(node->b, node->c);
        return node;
    }
    case expr_kind::CALL:
        return rewrite_call(*e);
    case expr_kind::SIGNED_CAST:
    case expr_kind::REPLICATE: {
        expr *node = copy_with_children(*e);
        node->a = rewrite(e->a, nullptr);
        return node;
    }
    default:
        return e;
    }
}

} // namespace hb::ir
