// desugar_expr.cpp - SystemVerilog expressions and statements, rewritten as plain Verilog.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/desugarer.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace hb::verilog
{

namespace
{

bool is_number_text(const expr *e, long long wanted)
{
    if (!e || e->kind != expr_kind::NUMBER ||
        e->bits.find_first_of("xz") != std::string_view::npos) {
        return false;
    }
    long long value = 0;
    for (char bit : e->bits) {
        value = value * 2 + (bit == '1' ? 1 : 0);
    }
    return value == wanted;
}

bool is_select(expr_kind kind)
{
    return kind == expr_kind::BIT_SELECT || kind == expr_kind::PART_SELECT ||
           kind == expr_kind::UP_SELECT || kind == expr_kind::DOWN_SELECT ||
           kind == expr_kind::MEMBER;
}

} // namespace

// How far up the packed array element `index` lies, in elements.
expr *desugarer::position(const type_info &array, expr *index)
{
    if (is_ascending(array.left, array.right)) {
        return binary("-", array.right, index);
    }
    if (is_number_text(array.right, 0)) {
        return index;
    }
    return binary("-", index, array.right);
}

// A name that is a signal or constant, not a memory.
bool desugarer::resolve_root(const expr &e, view &out)
{
    const entry *found = find(e.text, e.package, e.loc);
    if (!found || found->is_type || found->is_memory) {
        return false;
    }
    out.base = name_of(found->renamed.empty() ? e.text : found->renamed, e.loc);
    out.type = found->type;
    out.width = found->type ? found->type->width : nullptr;
    return true;
}

bool desugarer::resolve(const expr &e, view &out)
{
    if (e.kind == expr_kind::NAME) {
        return resolve_root(e, out);
    }
    if (e.kind == expr_kind::BIT_SELECT && e.a->kind == expr_kind::NAME) {
        const entry *found = find(e.a->text, e.a->package, e.loc);
        if (found && found->is_memory) { // one word of an unpacked array
            expr *word = node(arena_, expr_kind::BIT_SELECT, e.loc);
            word->a = name_of(e.a->text, e.loc);
            word->b = value(e.b);
            out.base = word;
            out.type = found->type;
            out.width = found->type ? found->type->width : nullptr;
            return true;
        }
    }
    if (!is_select(e.kind) || !resolve(*e.a, out) || !out.type) {
        return false;
    }
    const type_info &from = *out.type;
    if (e.kind == expr_kind::MEMBER) {
        const auto found = std::ranges::find_if(
            from.fields, [&](const type_field &f) { return f.name == e.text; });
        if (from.kind != type_info::shape::STRUCT || found == from.fields.end()) {
            error(e.loc, std::format("there is no field '{}' there", e.text));
            return false;
        }
        out.offset = sum(out.offset, found->offset);
        out.type = found->type;
        out.width = found->type->width;
        out.is_rewritten = true;
        return true;
    }
    bool is_array = from.kind == type_info::shape::ARRAY;
    if (!is_array && !out.is_rewritten) {
        return false; // a plain vector's bits: left for the lowering
    }
    if (from.kind == type_info::shape::STRUCT) {
        error(e.loc, "selecting bits of a whole struct isn't supported; name a field");
        return false;
    }
    expr *low = nullptr;   // the lowest index or bit selected
    expr *count = nullptr; // how many
    if (e.kind == expr_kind::BIT_SELECT) {
        low = value(e.b);
        count = number(1, e.loc);
    } else if (e.kind == expr_kind::PART_SELECT) {
        expr *first = value(e.b);
        expr *second = value(e.c);
        bool ascending = is_array && is_ascending(from.left, from.right);
        low = second;
        count = ascending ? binary("+", binary("-", second, first), number(1, e.loc))
                          : binary("+", binary("-", first, second), number(1, e.loc));
    } else {
        count = value(e.c);
        low = value(e.b);
        if (e.kind == expr_kind::DOWN_SELECT) {
            low = binary("+", binary("-", low, count), number(1, e.loc));
        }
    }
    bool is_one = e.kind == expr_kind::BIT_SELECT;
    out.is_rewritten = true;
    if (is_array) {
        const type_info &element = *from.element;
        expr *at = position(from, low);
        out.offset = sum(out.offset, binary("*", at, element.width));
        out.type = &element;
        out.width = element.width;
        if (!is_one) {
            type_info *part = make_type(type_info::shape::ARRAY);
            part->element = &element;
            part->left = binary("-", count, number(1, e.loc));
            part->right = number(0, e.loc);
            part->width = binary("*", count, element.width);
            out.type = part;
            out.width = part->width;
        }
        return true;
    }
    expr *lsb = from.lsb && !is_number_text(from.lsb, 0) ? from.lsb : nullptr;
    out.offset = sum(out.offset, lsb ? binary("-", low, lsb) : low);
    out.width = count;
    out.type = bits_type(count, false);
    return true;
}

expr *desugarer::selected(const view &v, location loc)
{
    bool is_whole =
        !v.offset && v.base->kind == expr_kind::NAME && find(v.base->text, {}, loc)->type == v.type;
    if (!v.offset && is_whole) {
        return v.base;
    }
    expr *part = node(arena_, expr_kind::UP_SELECT, loc);
    part->a = v.base;
    part->b = v.offset ? v.offset : number(0, loc);
    part->c = v.width;
    return part;
}

const type_info *desugarer::type_of(const expr *e)
{
    if (!e) {
        return nullptr;
    }
    if (e->kind == expr_kind::NAME) {
        const entry *found = find(e->text, e->package, e->loc);
        return found && !found->is_memory ? found->type : nullptr;
    }
    if (is_select(e->kind)) {
        std::size_t errors = diagnostics_.error_count();
        view v;
        bool ok = resolve(*e, v);
        return ok && diagnostics_.error_count() == errors ? v.type : nullptr;
    }
    if (e->kind == expr_kind::CALL) {
        const entry *found = find(e->text, e->package, e->loc);
        return found ? found->type : nullptr;
    }
    if (e->kind == expr_kind::TERNARY) {
        const type_info *chosen = type_of(e->b);
        return chosen ? chosen : type_of(e->c);
    }
    return nullptr;
}

// Unlike a value, a target is never wrapped in '$signed'.
expr *desugarer::target(const expr *e)
{
    if (e->kind == expr_kind::CONCAT) {
        auto *made = arena_.make<expr>(*e);
        std::vector<expr *> parts;
        for (const expr *part : e->args) {
            parts.push_back(target(part));
        }
        made->args = hb::common::make_array<expr *>(arena_, parts);
        return made;
    }
    if (is_select(e->kind)) {
        view v;
        if (resolve(*e, v) && v.is_rewritten) {
            return selected(v, e->loc);
        }
        auto *made = arena_.make<expr>(*e);
        made->a = target(e->a);
        made->b = e->kind == expr_kind::MEMBER ? nullptr : value(e->b);
        made->c = value(e->c);
        return made;
    }
    auto *made = arena_.make<expr>(*e);
    made->package = {};
    return made;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): as declared
expr *desugarer::sized_cast(expr *width, expr *operand, bool is_typed, bool is_signed, location loc)
{
    expr *made = node(arena_, expr_kind::CAST, loc);
    made->a = width;
    made->b = operand;
    made->is_sized = is_typed; // then 'is_signed' is the type's; otherwise the operand's stays
    made->is_signed = is_signed;
    return made;
}

expr *desugarer::cast(const expr &e)
{
    const expr &to = *e.a;
    const type_info *type = nullptr;
    if (to.kind == expr_kind::NAME && to.package.empty()) {
        if (to.text == "signed" || to.text == "unsigned") {
            expr *made = node(arena_, expr_kind::SYSTEM_CALL, e.loc);
            made->text = to.text;
            std::vector<expr *> args = {value(e.b)};
            made->args = hb::common::make_array<expr *>(arena_, args);
            return made;
        }
        if (to.text == "int" || to.text == "integer") {
            return sized_cast(number(32, e.loc), value(e.b), true, true, e.loc);
        }
        if (to.text == "logic" || to.text == "bit") {
            return sized_cast(number(1, e.loc), value(e.b), true, false, e.loc);
        }
    }
    if (to.kind == expr_kind::NAME) {
        const entry *found = find(to.text, to.package, to.loc);
        type = found && found->is_type ? found->type : nullptr;
    }
    if (!type) {
        return sized_cast(value(e.a), value(e.b), false, false, e.loc);
    }
    if (e.b->kind == expr_kind::PATTERN) {
        return pattern(*e.b, type);
    }
    return sized_cast(type->width, value(e.b, type), true, type->is_signed, e.loc);
}

expr *desugarer::struct_pattern(const expr &e, const type_info &type)
{
    bool is_positional =
        std::ranges::all_of(e.keys, [](const expr *key) { return key == nullptr; });
    if (is_positional && e.args.size() != type.fields.size()) {
        error(e.loc, "this pattern doesn't give each field one value");
        return number(0, e.loc);
    }
    std::vector<expr *> parts;
    for (std::size_t i = 0; i < type.fields.size(); ++i) {
        const type_field &field = type.fields[i];
        const expr *given = is_positional ? e.args[i] : nullptr;
        const expr *fallback = nullptr;
        for (std::size_t k = 0; k < e.keys.size() && !is_positional; ++k) {
            const expr *key = e.keys[k];
            if (key && key->kind == expr_kind::NAME && key->text == field.name) {
                given = e.args[k];
            } else if (key && key->kind == expr_kind::NAME && key->text == "default") {
                fallback = e.args[k];
            }
        }
        given = given ? given : fallback;
        if (!given) {
            error(e.loc, std::format("this pattern gives field '{}' no value", field.name));
            return number(0, e.loc);
        }
        expr *made = value(given, field.type);
        bool is_pattern = given->kind == expr_kind::PATTERN;
        parts.push_back(is_pattern ? made
                                   : sized_cast(field.type->width, made, true,
                                                field.type->is_signed, given->loc));
    }
    expr *joined = node(arena_, expr_kind::CONCAT, e.loc);
    joined->args = hb::common::make_array<expr *>(arena_, parts);
    return joined;
}

// An array's positional values go from its left index to its right one, the most significant
// first; ''{default: x}' repeats one value for every element.
expr *desugarer::array_pattern(const expr &e, const type_info &type)
{
    const type_info *element = type.element ? type.element : bits_type(number(1, e.loc), false);
    auto element_value = [&](const expr *given) {
        expr *made = value(given, element);
        return given->kind == expr_kind::PATTERN
                   ? made
                   : sized_cast(element->width, made, true, element->is_signed, given->loc);
    };
    std::vector<expr *> parts;
    const expr *fallback = nullptr;
    for (std::size_t k = 0; k < e.args.size(); ++k) {
        const expr *key = e.keys.empty() ? nullptr : e.keys[k];
        if (key && key->kind == expr_kind::NAME && key->text == "default") {
            fallback = e.args[k];
        } else if (key) {
            error(key->loc, "a pattern that names elements by index isn't supported yet");
        } else {
            parts.push_back(element_value(e.args[k]));
        }
    }
    if (fallback && !parts.empty()) {
        error(e.loc, "a pattern with both values and a default isn't supported yet");
    }
    expr *joined = node(arena_, fallback ? expr_kind::REPLICATE : expr_kind::CONCAT, e.loc);
    if (fallback) {
        if (type.kind == type_info::shape::ARRAY) {
            expr *first = is_ascending(type.left, type.right) ? type.right : type.left;
            expr *last = first == type.left ? type.right : type.left;
            joined->a = binary("+", binary("-", first, last), number(1, e.loc));
        } else {
            joined->a = type.width;
        }
        parts = {element_value(fallback)};
    }
    joined->args = hb::common::make_array<expr *>(arena_, parts);
    return joined;
}

expr *desugarer::pattern(const expr &e, const type_info *expected)
{
    if (!expected) {
        error(e.loc, "the type this pattern builds isn't known here");
        return number(0, e.loc);
    }
    if (e.a) { // ''{count{values}}'
        const type_info *element =
            expected->element ? expected->element : bits_type(number(1, e.loc), false);
        std::vector<expr *> repeated;
        for (const expr *given : e.args) {
            repeated.push_back(sized_cast(element->width, value(given, element), true,
                                          element->is_signed, given->loc));
        }
        expr *made = node(arena_, expr_kind::REPLICATE, e.loc);
        made->a = value(e.a);
        made->args = hb::common::make_array<expr *>(arena_, repeated);
        return made;
    }
    if (expected->kind == type_info::shape::STRUCT) {
        return struct_pattern(e, *expected);
    }
    return array_pattern(e, *expected);
}

// Whether `tested` is what `choice` names: a range, a value with don't-care bits, or a value.
expr *desugarer::matches(expr *tested, const expr &choice)
{
    if (choice.kind == expr_kind::RANGE) {
        expr *above = binary(">=", tested, value(choice.a));
        return binary("&&", above, binary("<=", tested, value(choice.b)));
    }
    if (choice.kind == expr_kind::NUMBER && choice.is_sized &&
        choice.bits.find_first_of("xz") != std::string_view::npos) {
        std::string ignored(choice.bits);
        std::string wanted(choice.bits);
        for (std::size_t i = 0; i < ignored.size(); ++i) {
            bool any = ignored[i] == 'x' || ignored[i] == 'z';
            ignored[i] = any ? '1' : '0';
            wanted[i] = any ? '0' : wanted[i];
        }
        auto *mask = arena_.make<expr>(choice);
        mask->bits = keep(ignored);
        auto *compared = arena_.make<expr>(choice);
        compared->bits = keep(wanted);
        // '~' after widening: bits above the item's own stay compared, against its zeros.
        expr *cared = node(arena_, expr_kind::UNARY, choice.loc);
        cared->text = "~";
        cared->a = mask;
        return binary("==", binary("&", tested, cared), compared);
    }
    return binary("==", tested, value(&choice));
}

expr *desugarer::inside(const expr &e)
{
    expr *tested = value(e.a);
    expr *any = nullptr;
    for (const expr *choice : e.args) {
        expr *one = matches(tested, *choice);
        any = any ? binary("||", any, one) : one;
    }
    return any ? any : number(0, e.loc);
}

// What '$bits' says of an expression, or null where that isn't known here.
expr *desugarer::bits_of(const expr &of)
{
    if (of.kind == expr_kind::CONCAT) {
        expr *total = nullptr;
        for (const expr *part : of.args) {
            expr *width = bits_of(*part);
            if (!width) {
                return nullptr;
            }
            total = sum(total, width);
        }
        return total;
    }
    if (of.kind == expr_kind::TERNARY) { // as wide as the wider arm, whichever is taken
        expr *first = bits_of(*of.b);
        expr *second = bits_of(*of.c);
        if (!first || !second) {
            return nullptr;
        }
        expr *wider = node(arena_, expr_kind::TERNARY, of.loc);
        wider->a = binary(">", first, second);
        wider->b = first;
        wider->c = second;
        return wider;
    }
    const type_info *type = nullptr;
    if (of.kind == expr_kind::NAME) {
        const entry *found = find(of.text, of.package, of.loc);
        type = found ? found->type : nullptr;
    } else {
        type = type_of(&of);
    }
    return type ? type->width : nullptr;
}

expr *desugarer::system_call(const expr &e)
{
    if (e.text == "bits" && e.args.size() == 1) {
        if (expr *width = bits_of(*e.args[0])) {
            return width;
        }
        error(e.loc, "the width '$bits' asks for isn't known here");
        return number(0, e.loc);
    }
    bool is_onehot = e.text == "onehot" || e.text == "onehot0";
    if (is_onehot && e.args.size() == 1) {
        expr *x = value(e.args[0]);
        // No two bits set: 'x & (x - 1)' is zero. 'onehot' also wants one.
        expr *lower = binary("-", x, number(1, e.loc));
        expr *alone = binary("==", binary("&", x, lower), number(0, e.loc));
        return e.text == "onehot0" ? alone : binary("&&", binary("!=", x, number(0, e.loc)), alone);
    }
    auto *made = arena_.make<expr>(e);
    std::vector<expr *> args;
    for (const expr *arg : e.args) {
        args.push_back(value(arg));
    }
    made->args = hb::common::make_array<expr *>(arena_, args);
    return made;
}

// Arguments given by name, in the order the function declares them.
std::vector<const expr *> desugarer::ordered(const expr &e, const routine &sub)
{
    std::vector<const expr *> out(sub.ports.size(), nullptr);
    for (std::size_t i = 0; i < e.args.size() && i < out.size() && e.keys.empty(); ++i) {
        out[i] = e.args[i];
    }
    for (std::size_t k = 0; k < e.keys.size(); ++k) {
        for (std::size_t i = 0; i < sub.ports.size(); ++i) {
            if (sub.ports[i]->name == e.keys[k]->text) {
                out[i] = e.args[k];
            }
        }
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = out[i] ? out[i] : sub.ports[i]->init;
    }
    if (std::ranges::count(out, nullptr) != 0 || e.args.size() > sub.ports.size()) {
        error(e.loc, std::format("'{}' needs each of its arguments once", e.text));
        return {};
    }
    return out;
}

expr *desugarer::call(const expr &e)
{
    const entry *found = find(e.text, e.package, e.loc); // brings a package's function in
    auto *made = arena_.make<expr>(e);
    made->package = {};
    made->keys = {};
    made->text = found && !found->renamed.empty() ? found->renamed : made->text;
    std::vector<const expr *> given(e.args.begin(), e.args.end());
    bool is_short = found && found->sub && e.args.size() < found->sub->ports.size();
    if ((!e.keys.empty() || is_short) && found && found->sub) {
        given = ordered(e, *found->sub);
    }
    std::vector<expr *> args;
    args.reserve(given.size());
    for (const expr *arg : given) {
        args.push_back(value(arg));
    }
    made->args = hb::common::make_array<expr *>(arena_, args);
    return made;
}

// A constant's value with the constants it names written out too.
expr *desugarer::inlined(const expr &e)
{
    if (e.kind == expr_kind::NAME) {
        const entry *found = find(e.text, e.package, e.loc);
        // A constant that names itself stays a name, which the lowering then refuses.
        if (found && found->constant && inlining_.insert(found->constant).second) {
            expr *made = inlined(*found->constant);
            inlining_.erase(found->constant);
            return made;
        }
    }
    auto *made = arena_.make<expr>(e);
    for (expr **child : {&made->a, &made->b, &made->c}) {
        *child = *child ? inlined(**child) : nullptr;
    }
    std::vector<expr *> args;
    for (const expr *arg : e.args) {
        args.push_back(inlined(*arg));
    }
    made->args = hb::common::make_array<expr *>(arena_, args);
    return made;
}

expr *desugarer::value(const expr *e, const type_info *expected)
{
    if (!e) {
        return nullptr;
    }
    auto *made = arena_.make<expr>(*e);
    switch (e->kind) {
    case expr_kind::NUMBER:
    case expr_kind::STRING:
    case expr_kind::FILL:
        return made;
    case expr_kind::NAME: {
        const entry *found = find(e->text, e->package, e->loc); // brings a package's constant in
        made->package = {};
        made->text = found && !found->renamed.empty() ? found->renamed : made->text;
        if (inlines_constants_ && found && found->constant) {
            return inlined(*found->constant);
        }
        return made;
    }
    case expr_kind::PATTERN:
        return pattern(*e, expected);
    case expr_kind::CAST:
        return cast(*e);
    case expr_kind::INSIDE:
        return inside(*e);
    case expr_kind::RANGE:
        error(e->loc, "a range is only for 'inside'");
        return number(0, e->loc);
    case expr_kind::SYSTEM_CALL:
        return system_call(*e);
    case expr_kind::CALL:
        return call(*e);
    case expr_kind::BIT_SELECT:
    case expr_kind::PART_SELECT:
    case expr_kind::UP_SELECT:
    case expr_kind::DOWN_SELECT:
    case expr_kind::MEMBER: {
        if (expr *bits = counter_bits(*e)) {
            return bits;
        }
        view v;
        if (resolve(*e, v) && v.is_rewritten) {
            expr *part = selected(v, e->loc);
            if (!v.type || !v.type->is_signed || v.type->kind != type_info::shape::VECTOR) {
                return part;
            }
            expr *wrapped = node(arena_, expr_kind::SYSTEM_CALL, e->loc);
            wrapped->text = "signed";
            std::vector<expr *> args = {part};
            wrapped->args = hb::common::make_array<expr *>(arena_, args);
            return wrapped;
        }
        made->a = value(e->a);
        made->b = e->kind == expr_kind::MEMBER ? nullptr : value(e->b);
        made->c = value(e->c);
        return made;
    }
    case expr_kind::TERNARY:
        made->a = value(e->a);
        made->b = value(e->b, expected);
        made->c = value(e->c, expected);
        return made;
    case expr_kind::BINARY: {
        bool compares = e->text == "==" || e->text == "!=";
        made->a = value(e->a, compares ? type_of(e->b) : nullptr);
        made->b = value(e->b, compares ? type_of(e->a) : nullptr);
        std::optional<long long> x = constant_of(made->a);
        std::optional<long long> y = constant_of(made->b);
        expr *simpler = x && y ? folded(made->text, made->a, made->b) : nullptr;
        return simpler ? simpler : made;
    }
    case expr_kind::CONCAT:
    case expr_kind::REPLICATE:
    case expr_kind::UNARY:
    case expr_kind::STREAM:
        break;
    }
    made->a = value(e->a);
    std::vector<expr *> args;
    for (const expr *arg : e->args) {
        args.push_back(value(arg));
    }
    made->args = hb::common::make_array<expr *>(arena_, args);
    return made;
}

// 'i[11:0]' of a loop counter or genvar, which is an integer to the lowering: shifted down and
// cut to the width. Null if `e` is something else.
expr *desugarer::counter_bits(const expr &e)
{
    if ((e.kind != expr_kind::BIT_SELECT && e.kind != expr_kind::PART_SELECT) ||
        e.a->kind != expr_kind::NAME) {
        return nullptr;
    }
    const entry *found = find(e.a->text, e.a->package, e.loc);
    if (!found || found->is_type || !found->type || !found->type->is_integer || found->constant) {
        return nullptr;
    }
    expr *first = value(e.b);
    expr *low = e.kind == expr_kind::BIT_SELECT ? first : value(e.c);
    expr *width = e.kind == expr_kind::BIT_SELECT
                      ? number(1, e.loc)
                      : binary("+", binary("-", first, low), number(1, e.loc));
    expr *shifted = name_of(e.a->text, e.loc);
    if (constant_of(low) != 0) {
        shifted = binary(">>", shifted, low);
    }
    return sized_cast(width, shifted, true, false, e.loc);
}

// 'case (x) inside' as the 'if .. else if ..' chain it means; 'default' is the last 'else'.
stmt *desugarer::inside_case(const stmt &s)
{
    expr *tested = value(s.value);
    stmt *otherwise = nullptr;
    for (const case_item &choice : s.items) {
        if (choice.values.empty()) {
            otherwise = statement(choice.body);
        }
    }
    stmt *chain = otherwise;
    for (std::size_t i = s.items.size(); i-- > 0;) {
        const case_item &choice = s.items[i];
        if (choice.values.empty()) {
            continue;
        }
        expr *any = nullptr;
        for (const expr *wanted : choice.values) {
            expr *one = matches(tested, *wanted);
            any = any ? binary("||", any, one) : one;
        }
        auto *test = arena_.make<stmt>();
        test->kind = stmt_kind::IF;
        test->loc = choice.loc;
        test->value = any;
        test->then_body = statement(choice.body);
        test->else_body = chain;
        chain = test;
    }
    if (!chain) {
        chain = arena_.make<stmt>();
        chain->loc = s.loc;
    }
    return chain;
}

stmt *desugarer::statement(const stmt *s)
{
    if (!s) {
        return nullptr;
    }
    if (s->kind == stmt_kind::CASE && s->is_inside) {
        return inside_case(*s);
    }
    auto *made = arena_.make<stmt>(*s);
    std::vector<stmt *> body;
    for (const stmt *inner : s->body) {
        body.push_back(statement(inner));
    }
    made->body = hb::common::make_array<stmt *>(arena_, body);
    made->start = statement(s->start);
    made->step = statement(s->step);
    made->then_body = statement(s->then_body);
    made->else_body = statement(s->else_body);
    if (s->kind == stmt_kind::ASSIGN) {
        made->target = target(s->target);
        made->value = value(s->value, type_of(s->target));
        return made;
    }
    made->value = value(s->value, s->kind == stmt_kind::RETURN ? return_type_ : nullptr);
    std::vector<expr *> args;
    for (const expr *arg : s->args) {
        args.push_back(value(arg));
    }
    made->args = hb::common::make_array<expr *>(arena_, args);
    std::vector<case_item> items;
    const type_info *selector = s->kind == stmt_kind::CASE ? type_of(s->value) : nullptr;
    for (const case_item &choice : s->items) {
        case_item copied = choice;
        std::vector<expr *> values;
        for (const expr *wanted : choice.values) {
            values.push_back(value(wanted, selector));
        }
        copied.values = hb::common::make_array<expr *>(arena_, values);
        copied.body = statement(choice.body);
        items.push_back(copied);
    }
    made->items = hb::common::make_array<case_item>(arena_, items);
    return made;
}

} // namespace hb::verilog
