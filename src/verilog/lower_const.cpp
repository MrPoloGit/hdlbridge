// lower_const.cpp - constant expressions: their values, and how they depend on parameters.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace hb::verilog
{

namespace
{

long long bits_value(std::string_view bits, bool is_signed)
{
    long long value = is_signed && bits.front() == '1' ? -1 : 0;
    for (char bit : bits) {
        value = static_cast<long long>((static_cast<unsigned long long>(value) << 1U) |
                                       (bit == '1' ? 1U : 0U));
    }
    return value;
}

long long ceiling_log2(long long value)
{
    long long result = 0;
    for (long long left = value - 1; left > 0; left >>= 1) {
        ++result;
    }
    return result;
}

// The value of a binary operator on two numbers; false for a division by zero or a bad count.
bool apply(std::string_view op, long long a, long long b, long long &out)
{
    auto ua = static_cast<unsigned long long>(a);
    auto ub = static_cast<unsigned long long>(b);
    bool is_count = b >= 0 && b < 63;
    if ((op == "/" || op == "%") && b != 0 && b != -1) {
        out = op == "/" ? a / b : a % b;
    } else if (op == "+") {
        out = static_cast<long long>(ua + ub);
    } else if (op == "-") {
        out = static_cast<long long>(ua - ub);
    } else if (op == "*") {
        out = static_cast<long long>(ua * ub);
    } else if ((op == "<<" || op == "<<<") && is_count) {
        out = static_cast<long long>(ua << ub);
    } else if ((op == ">>" || op == ">>>") && is_count) {
        out = a >> b;
    } else if (op == "**" && is_count) {
        unsigned long long result = 1;
        for (long long i = 0; i < b; ++i) {
            result *= ua;
        }
        out = static_cast<long long>(result);
    } else if (op == "==" || op == "===") {
        out = a == b;
    } else if (op == "!=" || op == "!==") {
        out = a != b;
    } else if (op == "<") {
        out = a < b;
    } else if (op == "<=") {
        out = a <= b;
    } else if (op == ">") {
        out = a > b;
    } else if (op == ">=") {
        out = a >= b;
    } else if (op == "&") {
        out = a & b;
    } else if (op == "|") {
        out = a | b;
    } else if (op == "^") {
        out = a ^ b;
    } else if (op == "&&") {
        out = a != 0 && b != 0;
    } else if (op == "||") {
        out = a != 0 || b != 0;
    } else {
        return false;
    }
    return true;
}

bool operator_of(std::string_view text, hb::ir::binary_op &out)
{
    using hb::ir::binary_op;
    static const std::map<std::string_view, binary_op> table = {
        {"+", binary_op::ADD},          {"-", binary_op::SUB},         {"*", binary_op::MUL},
        {"/", binary_op::DIV},          {"%", binary_op::REM},         {"**", binary_op::POW},
        {"==", binary_op::EQ},          {"!=", binary_op::NEQ},        {"<", binary_op::LT},
        {"<=", binary_op::LTE},         {">", binary_op::GT},          {">=", binary_op::GTE},
        {"&&", binary_op::LOGICAL_AND}, {"||", binary_op::LOGICAL_OR},
    };
    auto found = table.find(text);
    if (found == table.end()) {
        return false;
    }
    out = found->second;
    return true;
}

} // namespace

// Whether evaluate() can work `e` out: only numbers and parameters take part.
bool lowerer::is_constant_expression(const expr &e)
{
    if (e.kind == expr_kind::NAME) {
        const symbol *s = find(e.text);
        return s && s->is_constant();
    }
    if (e.kind != expr_kind::NUMBER && e.kind != expr_kind::STRING && e.kind != expr_kind::UNARY &&
        e.kind != expr_kind::BINARY && e.kind != expr_kind::TERNARY &&
        e.kind != expr_kind::SYSTEM_CALL && e.kind != expr_kind::CONCAT &&
        e.kind != expr_kind::REPLICATE) {
        return false;
    }
    for (const expr *child : {e.a, e.b, e.c}) {
        if (child && !is_constant_expression(*child)) {
            return false;
        }
    }
    return std::ranges::all_of(
        e.args, [this](const expr *child) { return is_constant_expression(*child); });
}

amount lowerer::evaluate(const expr &e)
{
    if (e.kind == expr_kind::NUMBER || e.kind == expr_kind::STRING) {
        if (e.bits.size() > 63 &&
            e.bits.substr(0, e.bits.size() - 63).find('1') != std::string_view::npos) {
            error(e.loc, "this constant doesn't fit 64 bits");
        }
        if (e.bits.find_first_of("xz") != std::string_view::npos) {
            error(e.loc, "a constant used as a number can't hold x or z");
        }
        return constant_amount(bits_value(e.bits, e.is_signed));
    }
    if (e.kind == expr_kind::NAME) {
        symbol *s = find(e.text);
        if (!s || !s->is_constant()) {
            error(e.loc,
                  std::format("'{}' isn't a constant; only parameters can be used here", e.text));
            return constant_amount(1);
        }
        if (long long limit = std::exchange(s->wraps_at, 0); limit != 0) {
            require(hb::ir::binary_op::LT, s->value, constant_amount(limit));
            require(hb::ir::binary_op::GTE, s->value, constant_amount(s->is_signed ? -limit : 0));
        }
        return s->value;
    }
    if (e.kind == expr_kind::SYSTEM_CALL && e.args.size() == 1) {
        amount argument = evaluate(*e.args[0]);
        if (e.text == "signed" || e.text == "unsigned") {
            return argument;
        }
        if (e.text == "clog2") {
            long long result = ceiling_log2(argument.value);
            return argument.is_constant() ? constant_amount(result) : opaque(e, result);
        }
    }
    if (e.kind == expr_kind::TERNARY) {
        amount condition = evaluate(*e.a);
        amount chosen = evaluate(condition.value != 0 ? *e.b : *e.c);
        return condition.is_constant() ? chosen : opaque(e, chosen.value);
    }
    if (e.kind == expr_kind::UNARY || e.kind == expr_kind::BINARY) {
        return evaluate_operator(e);
    }
    if (e.kind == expr_kind::CONCAT || e.kind == expr_kind::REPLICATE) {
        return evaluate_concat(e);
    }
    error(e.loc, "this expression can't be used where a constant is needed");
    return constant_amount(1);
}

amount lowerer::evaluate_operator(const expr &e)
{
    amount a = evaluate(*e.a);
    if (e.kind == expr_kind::UNARY) {
        if (e.text == "-") {
            return scale(a, -1);
        }
        if (e.text == "+") {
            return a;
        }
        if (e.text != "!" && e.text != "~") {
            error(e.loc, std::format("'{}' isn't supported in a constant expression", e.text));
            return a;
        }
        long long result = e.text == "!" ? a.value == 0 : ~a.value;
        return a.is_constant() ? constant_amount(result) : opaque(e, result);
    }
    amount b = evaluate(*e.b);
    if (e.text == "+") {
        return add(a, b);
    }
    if (e.text == "-") {
        return subtract(a, b);
    }
    if (e.text == "*" && (a.is_constant() || b.is_constant())) {
        return a.is_constant() ? scale(b, a.value) : scale(a, b.value);
    }
    long long result = 0;
    if (!apply(e.text, a.value, b.value, result)) {
        error(e.loc, std::format("'{}' can't be worked out here", e.text));
        return constant_amount(1);
    }
    return a.is_constant() && b.is_constant() ? constant_amount(result) : opaque(e, result);
}

// '{a, b}' or '{n{a}}' of numbers and parameters, as one number.
amount lowerer::evaluate_concat(const expr &e)
{
    long long times = e.kind == expr_kind::REPLICATE ? evaluate(*e.a).value : 1;
    unsigned long long result = 0;
    long long used = 0;
    for (long long i = 0; i < times && used < 64; ++i) {
        for (const expr *part : e.args) {
            amount width = self_type(*part).width;
            amount value = evaluate(*part);
            if (!width.is_constant() || !value.is_constant()) {
                error(part->loc,
                      "a concatenation used as a number can't depend on a parameter yet");
            }
            used += width.value;
            if (width.value <= 0 || used > 63) {
                error(part->loc, "a concatenation used as a number must have 1 to 63 bits");
                return constant_amount(0);
            }
            auto bits = static_cast<unsigned>(width.value);
            result = (result << bits) |
                     (static_cast<unsigned long long>(value.value) & ((1ULL << bits) - 1));
        }
    }
    return constant_amount(static_cast<long long>(result));
}

// A non-linear function of parameters is one unknown, matched by how it is written.
amount lowerer::opaque(const expr &e, long long value)
{
    std::string key = expression_key(e);
    if (!atoms_.contains(key)) {
        bool outer = std::exchange(expands_, true);
        atoms_[key] = {integer_tree(e), value};
        expands_ = outer;
    }
    amount a;
    a.value = value;
    a.terms[key] = 1;
    return a;
}

std::string lowerer::expression_key(const expr &e) const
{
    std::string_view text = e.text;
    if (e.kind == expr_kind::NAME) {
        if (auto found = symbols_.find(text); found != symbols_.end()) {
            text = found->second.name;
        }
    }
    std::string key = std::format("({} {} {}", static_cast<int>(e.kind), text, e.bits);
    for (const expr *child : {e.a, e.b, e.c}) {
        key += child ? expression_key(*child) : "-";
    }
    for (const expr *child : e.args) {
        key += expression_key(*child);
    }
    return key + ")";
}

// An integer-valued IR tree has width 0.
hb::ir::expr *lowerer::integer_constant(long long value)
{
    auto *e = arena_.make<hb::ir::expr>();
    e->kind = hb::ir::expr_kind::INT_CONST;
    e->text = keep(std::to_string(value));
    return e;
}

hb::ir::expr *lowerer::integer_tree(const expr &e)
{
    if (e.kind == expr_kind::NAME) {
        const symbol *s = find(e.text);
        if (s && s->tree) {
            return s->tree;
        }
        if (s && s->expansion && expands_) {
            return s->expansion;
        }
        if (s && s->is_unrolled && s->value.is_constant()) {
            return integer_constant(s->value.value);
        }
        if (s && s->is_constant()) {
            auto *name = arena_.make<hb::ir::expr>();
            name->text = s->name;
            return name;
        }
        error(e.loc, std::format("'{}' isn't a constant", e.text));
        return integer_constant(0);
    }
    if (e.kind == expr_kind::NUMBER) {
        return integer_constant(evaluate(e).value);
    }
    if (e.kind == expr_kind::BINARY || e.kind == expr_kind::UNARY) {
        return integer_operator(e);
    }
    if (e.kind == expr_kind::TERNARY) {
        auto *cond = arena_.make<hb::ir::expr>();
        cond->kind = hb::ir::expr_kind::COND;
        cond->a = integer_tree(*e.a);
        cond->b = integer_tree(*e.b);
        cond->c = integer_tree(*e.c);
        return cond;
    }
    if (e.kind == expr_kind::SYSTEM_CALL && e.args.size() == 1 && e.text == "clog2") {
        auto *call = arena_.make<hb::ir::expr>();
        call->kind = hb::ir::expr_kind::CALL;
        call->text = "$clog2";
        std::vector<hb::ir::expr *> args = {integer_tree(*e.args[0])};
        call->args = hb::common::make_array<hb::ir::expr *>(arena_, args);
        return call;
    }
    error(e.loc, "this expression can't depend on a parameter yet");
    return integer_constant(0);
}

hb::ir::expr *lowerer::integer_operator(const expr &e)
{
    auto *result = arena_.make<hb::ir::expr>();
    if (e.kind == expr_kind::UNARY) {
        if (e.text == "+") {
            return integer_tree(*e.a);
        }
        result->kind = hb::ir::expr_kind::UNARY;
        result->uop = e.text == "-" ? hb::ir::unary_op::NEGATE : hb::ir::unary_op::LOGICAL_NOT;
        if (e.text != "-" && e.text != "!") {
            error(e.loc, std::format("'{}' of a parameter isn't supported here", e.text));
        }
        result->a = integer_tree(*e.a);
        return result;
    }
    result->kind = hb::ir::expr_kind::BINARY;
    if (!operator_of(e.text, result->bop)) {
        error(e.loc, std::format("'{}' of a parameter isn't supported here", e.text));
    }
    result->a = integer_tree(*e.a);
    result->b = integer_tree(*e.b);
    return result;
}

// One parameter or non-linear atom of an amount, times how often it counts.
hb::ir::expr *lowerer::term_tree(const std::string &key, long long magnitude, long long &value)
{
    hb::ir::expr *term = nullptr;
    if (auto found = atoms_.find(key); found != atoms_.end()) {
        term = found->second.tree;
        value = found->second.value;
    } else {
        const symbol *s = find(key);
        term = arena_.make<hb::ir::expr>();
        term->text = s ? s->name : keep(key);
        value = s ? s->value.value : 0;
    }
    if (magnitude == 1) {
        return term;
    }
    auto *product = arena_.make<hb::ir::expr>();
    product->kind = hb::ir::expr_kind::BINARY;
    product->bop = hb::ir::binary_op::MUL;
    product->a = term;
    product->b = integer_constant(magnitude);
    return product;
}

// The integer tree of an amount: what is added first, then what is left over, then what is
// taken away, so that '24 - i * 8' stays that way round.
hb::ir::expr *lowerer::amount_tree(const amount &a)
{
    hb::ir::expr *sum = nullptr;
    long long rest = a.value;
    std::vector<hb::ir::expr *> subtracted;
    auto join = [&](hb::ir::binary_op op, hb::ir::expr *right) {
        auto *e = arena_.make<hb::ir::expr>();
        e->kind = hb::ir::expr_kind::BINARY;
        e->bop = op;
        e->a = sum;
        e->b = right;
        sum = e;
    };
    for (const auto &[key, factor] : a.terms) {
        long long value = 0;
        hb::ir::expr *term = term_tree(key, factor < 0 ? -factor : factor, value);
        rest -= factor * value;
        if (factor < 0) {
            subtracted.push_back(term);
        } else if (sum) {
            join(hb::ir::binary_op::ADD, term);
        } else {
            sum = term;
        }
    }
    if (!sum) {
        sum = integer_constant(rest);
    } else if (rest != 0) {
        join(rest < 0 ? hb::ir::binary_op::SUB : hb::ir::binary_op::ADD,
             integer_constant(rest < 0 ? -rest : rest));
    }
    for (hb::ir::expr *term : subtracted) {
        join(hb::ir::binary_op::SUB, term);
    }
    return sum;
}

// Records what elaboration must check because it depends on the parameters.
void lowerer::require(hb::ir::binary_op op, const amount &a, const amount &b)
{
    auto *e = arena_.make<hb::ir::expr>();
    e->kind = hb::ir::expr_kind::BINARY;
    e->bop = op;
    e->a = amount_tree(a);
    e->b = amount_tree(b);
    checks_.push_back(e);
}

// Whether a > b. When that depends on the parameters, the defaults decide and it is checked.
bool lowerer::is_larger(const amount &a, const amount &b, location loc)
{
    if (a.terms == b.terms) {
        return a.value > b.value;
    }
    bool result = a.value > b.value;
    std::string key = std::format("{} {}", a.value, b.value);
    for (const amount *side : {&a, &b}) {
        for (const auto &[name, factor] : side->terms) {
            key += std::format(" {}*{}", factor, name);
        }
        key += ";";
    }
    if (!required_.insert(key).second) {
        return result;
    }
    warn(loc,
         "which of two widths is larger depends on the parameters; elaboration will fail if it "
         "turns out differently from the defaults",
         "WIDTH");
    require(result ? hb::ir::binary_op::GTE : hb::ir::binary_op::LTE, a, b);
    return result;
}

// The larger with the default parameters, recording nothing: order_widths() does that.
amount lowerer::either(const amount &a, const amount &b) { return b.value > a.value ? b : a; }

amount lowerer::larger(const amount &a, const amount &b, location loc)
{
    return is_larger(b, a, loc) ? b : a;
}

} // namespace hb::verilog
