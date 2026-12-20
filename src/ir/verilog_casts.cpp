// verilog_casts.cpp - SystemVerilog size casts as Verilog functions.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cctype>
#include <format>

#include "common/arena.hpp"
#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"
#include "ir/walk.hpp"

namespace hb::ir
{

namespace
{

// A text that tells two width expressions apart, so that equal ones share one function.
std::string key_of(const expr *e)
{
    if (!e) {
        return "";
    }
    switch (e->kind) {
    case expr_kind::NAME:
    case expr_kind::INT_CONST:
        return std::string(e->text);
    case expr_kind::BINARY:
        return std::format("({} {} {})", key_of(e->a), static_cast<int>(e->bop), key_of(e->b));
    default:
        return std::format("@{}", static_cast<const void *>(e));
    }
}

void collect_names(const expr *e, std::unordered_set<std::string_view> &out)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME) {
        out.insert(e->text);
    }
    for_each_child(*e, [&](const expr &child) { collect_names(&child, out); });
}

} // namespace

// The innermost open generate block whose constants a cast width names, or -1 for the module.
int verilog_lowerer::helper_home(const cast_width &width) const
{
    std::string text = width.is_int ? "" : std::string(width.text);
    std::unordered_set<std::string_view> names;
    if (width.symbolic) {
        collect_names(width.symbolic, names);
    }
    for (std::size_t i = 0; i < text.size();) {
        std::size_t end = i;
        while (end < text.size() &&
               (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '_')) {
            ++end;
        }
        if (end > i) {
            names.insert(std::string_view(text).substr(i, end - i));
        }
        i = end + 1;
    }
    int home = -1;
    for (std::string_view name : names) {
        std::string key = this->key(name);
        for (std::size_t depth = scopes_.size(); depth-- > 0;) {
            if (!scopes_[depth].contains(key)) {
                continue;
            }
            for (std::size_t arm = arm_starts_.size(); arm-- > 0;) {
                if (arm_starts_[arm] <= depth) {
                    home = std::max(home, static_cast<int>(arm));
                    break;
                }
            }
            break;
        }
    }
    return home;
}

const function *verilog_lowerer::find_helper(std::string_view name) const
{
    for (const function &f : helpers_) {
        if (f.name == name) {
            return &f;
        }
    }
    for (const std::vector<function> &arm : arm_helpers_) {
        for (const function &f : arm) {
            if (f.name == name) {
                return &f;
            }
        }
    }
    return nullptr;
}

// `N'(x)` is x as if assigned to an N-bit variable, which is exactly what passing it to a function
// with an N-bit argument does. The function returns that argument, signed if x was.
std::string_view verilog_lowerer::cast_function(const cast_width &width, bool is_signed, int source,
                                                int widen, bool widen_signed)
{
    std::string kind = "n" + std::to_string(width.number);
    if (width.is_int) {
        kind = "int";
    } else if (width.symbolic) {
        kind = "e" + key_of(width.symbolic);
    } else if (!width.text.empty()) {
        kind = "t" + std::string(width.text);
    }
    std::string key = std::string(is_signed ? "s" : "u") + "m" + std::to_string(source) + kind;
    if (widen > 0) {
        key += std::string(widen_signed ? "x" : "z") + std::to_string(widen);
    }
    int home = helper_home(width);
    key += "@" + std::to_string(home < 0 ? -1 : arm_ids_[static_cast<std::size_t>(home)]);
    auto known = cast_names_.find(key);
    if (known != cast_names_.end()) {
        return known->second;
    }
    type result;
    result.is_vector = true;
    if (width.is_int) {
        result.width = 32;
        is_signed = true;
    } else if (width.symbolic) {
        result.width_hi_expr = binary(binary_op::SUB, width.symbolic, int_const(1));
        result.width_lo_expr = int_const(0);
    } else if (!width.text.empty()) {
        result.width_expr = store("(" + std::string(width.text) + ")-1");
        result.width = 2;
    } else {
        result.width = width.number;
    }
    std::string name = std::format("hb_{}cast_{}", is_signed ? "s" : "", helper_count_++);
    std::string_view stored = store(name);
    param argument;
    argument.name = "x";
    argument.kind = result;
    expr *value = name_ref("x");
    if (source > 0) {
        // A wider argument keeps the operand's own width; the low bits are chosen explicitly.
        argument.kind.width = source;
        value = make(expr_kind::SLICE);
        value->a = name_ref("x");
        value->slice_hi = result.width - 1;
        value->slice_lo = 0;
    }
    if (widen > 0) {
        // The operand keeps its own width, so what it computes is what VHDL computes.
        argument.kind.width = widen;
        argument.kind.is_signed = widen_signed;
        expr *pad = make(expr_kind::REPLICATE);
        pad->replicate_count = result.width - widen;
        pad->a = make(expr_kind::BIT_CONST);
        pad->a->text = "0";
        if (widen_signed) {
            pad->a = make(expr_kind::INDEX);
            pad->a->a = name_ref("x");
            pad->a->b = int_const(widen - 1);
        }
        value = binary(binary_op::CONCAT, pad, name_ref("x"));
    }
    result.is_signed = is_signed;
    function helper;
    helper.name = stored;
    helper.params = hb::common::make_array<param>(arena_, std::vector<param>{argument});
    helper.return_type = result;
    helper.narrows = source > 0;
    helper.body =
        hb::common::make_array<stmt *>(arena_, std::vector<stmt *>{assign_stmt(stored, value)});
    (home < 0 ? helpers_ : arm_helpers_[static_cast<std::size_t>(home)]).push_back(helper);
    if (is_signed) {
        signed_helpers_.insert(stored);
    }
    cast_names_.emplace(key, stored);
    return stored;
}

expr *verilog_lowerer::signed_of(expr *value)
{
    expr *cast = make(expr_kind::SIGNED_CAST);
    cast->a = value;
    return cast;
}

// The top bit of a name, a word of one, or a part of one, read as signed: what sign extension
// repeats. Null for anything else, which could not be selected from.
expr *verilog_lowerer::top_bit(const expr *operand, long long width)
{
    const expr *inner = operand->kind == expr_kind::SIGNED_CAST ? operand->a : operand;
    expr *bit = make(expr_kind::INDEX);
    if (inner->kind == expr_kind::SLICE && !inner->slice_hi_expr && inner->indexed_width == 0 &&
        (inner->a->kind == expr_kind::NAME || inner->a->kind == expr_kind::INDEX)) {
        bit->a = inner->a;
        bit->b = int_const(inner->slice_hi);
        return bit;
    }
    int low = 0;
    if (inner->kind == expr_kind::NAME) {
        const bound_name *bound = lookup(inner->text);
        if (!bound) {
            return nullptr;
        }
        low = bound->kind.low;
    } else if (inner->kind != expr_kind::INDEX) {
        return nullptr;
    }
    bit->a = shared(inner);
    bit->b = int_const(low + width - 1);
    return bit;
}

// `operand` resized to `target` bits with plain operators, if its own width is known: the common
// casts then need no function, and no width warning follows. Null when only a function can say it.
expr *verilog_lowerer::resize_directly(expr *operand, int target, bool want_signed)
{
    std::optional<long long> have = known_width(operand);
    if (!have) {
        return nullptr;
    }
    bool operand_signed = is_signed_value(operand);
    bool leaf = is_self_determined(operand);
    expr *out = nullptr;
    bool out_signed = false;
    if (operand->kind == expr_kind::INT_CONST && target <= 62) {
        type word;
        word.width = target;
        out = sized(operand, word);
    } else if (target == *have) {
        // `{x}` is sized on its own: the cast keeps a sum from growing with what surrounds it.
        out = operand;
        out_signed = operand_signed;
        if (!leaf) {
            if (has_no_size(operand)) {
                return nullptr; // no concatenation takes it, so a function has to
            }
            out = make(expr_kind::REPLICATE);
            out->replicate_count = 1;
            out->a = operand;
        }
    } else if (target > *have) {
        expr *pad = make(expr_kind::REPLICATE);
        pad->replicate_count = static_cast<int>(target - *have);
        expr *fill = operand_signed && leaf ? top_bit(operand, *have) : nullptr;
        if (operand_signed && leaf && !fill) {
            return nullptr;
        }
        if (!fill) {
            fill = make(expr_kind::BIT_CONST);
            fill->text = "0";
        }
        pad->a = fill;
        if (leaf) {
            out = binary(binary_op::CONCAT, pad, operand);
        } else {
            // A sum with a zero of the full width is evaluated that wide.
            pad->replicate_count = target;
            out = binary(binary_op::ADD, operand_signed ? signed_of(pad) : pad, operand);
            out_signed = operand_signed;
        }
    } else if (operand->kind == expr_kind::NAME) {
        const bound_name *bound = lookup(operand->text);
        if (!bound || bound->kind.array_depth > 0) {
            return nullptr;
        }
        out = make(expr_kind::SLICE);
        out->a = operand;
        out->slice_hi = bound->kind.low + target - 1;
        out->slice_lo = bound->kind.low;
    } else {
        return nullptr;
    }
    return want_signed && !out_signed ? signed_of(out) : out;
}

// Verilog widens a narrower unsigned operand to its context anyway. Written out, the same value
// reads as meant to Verilator, which warns about the implicit one.
expr *verilog_lowerer::spell_out_extension(expr *e, long long to)
{
    bool arithmetic =
        e->kind == expr_kind::BINARY &&
        (e->bop == binary_op::ADD || e->bop == binary_op::SUB || e->bop == binary_op::MUL ||
         e->bop == binary_op::REM || e->bop == binary_op::DIV);
    if (arithmetic) {
        expr *node = copy_with_children(*e);
        node->a = spell_out_extension(e->a, to);
        node->b = spell_out_extension(e->b, to);
        return node;
    }
    bool leaf =
        e->kind == expr_kind::NAME || e->kind == expr_kind::SLICE || e->kind == expr_kind::INDEX;
    std::optional<long long> have = leaf ? known_width(e) : std::nullopt;
    if (!have || *have >= to || is_signed_value(e)) {
        return e;
    }
    expr *wide = resize_directly(e, static_cast<int>(to), false);
    return wide ? wide : e;
}

// An unsigned name whose width depends on a generic, padded with zeros to `target` bits: the
// pad's width is the difference, which only elaboration knows. Null for anything else.
expr *verilog_lowerer::pad_symbolic(expr *operand, int target, bool want_signed)
{
    // A pad can't cut, so with 'casts_symbolic' the size cast does both.
    if (options_.casts_symbolic || target <= 0 || operand->kind != expr_kind::NAME ||
        is_signed_value(operand) || known_width(operand)) {
        return nullptr;
    }
    std::optional<type> kind = type_of(operand);
    std::optional<position> width = kind ? type_width(*kind, true) : std::nullopt;
    if (!width || !width->symbolic) {
        return nullptr;
    }
    expr *pad = make(expr_kind::REPLICATE);
    pad->a = make(expr_kind::BIT_CONST);
    pad->a->text = "0";
    pad->b = binary(binary_op::SUB, int_const(target - width->constant), width->symbolic);
    expr *out = binary(binary_op::CONCAT, pad, operand);
    return want_signed ? signed_of(out) : out;
}

expr *verilog_lowerer::make_cast(const cast_width &width, expr *operand,
                                 std::optional<bool> result_signed)
{
    bool is_signed = result_signed.value_or(width.is_int || is_signed_value(operand));
    bool sized_by_name = width.symbolic || !width.text.empty();
    int target = width.is_int ? 32 : width.number;
    if (sized_by_name && !width.is_int) {
        target = 0;
    }
    if (target > 0) {
        if (expr *direct = resize_directly(operand, target, is_signed)) {
            return direct;
        }
    }
    std::optional<long long> have = target > 0 ? known_width(operand) : std::nullopt;
    int source = have && *have > target ? static_cast<int>(*have) : 0;
    int widen = have && *have < target ? static_cast<int>(*have) : 0;
    if (source > 0) {
        operand = spell_out_extension(operand, source);
    }
    if (expr *padded = pad_symbolic(operand, target, is_signed)) {
        return padded;
    }
    expr *call = make(expr_kind::CALL);
    call->text = cast_function(width, is_signed, source, widen, is_signed_value(operand));
    call->args = hb::common::make_array<expr *>(arena_, std::vector<expr *>{operand});
    return call;
}

// The Verilog front end's resize: 'a' is worked out at its own width, then cut to the low bits
// or extended, by its sign bit when the node is signed.
expr *verilog_lowerer::lower_resize(expr &e)
{
    cast_width width;
    if (e.width_expr) {
        width.symbolic = rewrite(shared(e.width_expr), nullptr);
    } else {
        width.number = e.width;
    }
    expr *operand = rewrite(e.a, nullptr);
    bool is_signed = is_signed_value(operand);
    // Cutting keeps the same low bits however the operand is sized or signed. It needs no
    // concatenation, which Verilog refuses for a genvar: that has no size of its own.
    std::optional<long long> have = known_width(operand);
    if (!width.symbolic && have && width.number < *have) {
        return make_cast(width, operand, e.is_signed);
    }
    // A concatenation is sized on its own and unsigned, so a sum does not widen with the result.
    if (!is_self_determined(operand) || (is_signed && !e.is_signed)) {
        expr *alone = make(expr_kind::REPLICATE);
        alone->replicate_count = 1;
        alone->a = operand;
        operand = alone;
        is_signed = false;
    }
    if (e.is_signed && !is_signed) {
        operand = signed_of(operand);
    }
    return make_cast(width, operand);
}

expr *verilog_lowerer::lower_size_cast(expr &e)
{
    cast_width width;
    if (e.b) {
        width.symbolic = rewrite(e.b, nullptr);
    } else if (e.text == "int") {
        width.is_int = true;
    } else if (!e.text.empty() &&
               e.text.find_first_not_of("0123456789") == std::string_view::npos) {
        width.number = std::stoi(std::string(e.text));
    } else {
        width.text = e.text;
    }
    return make_cast(width, rewrite(e.a, nullptr));
}

} // namespace hb::ir
