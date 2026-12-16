// const_eval.cpp - constant folding plus a small interpreter for constant functions.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/const_eval.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

#include "common/case.hpp"

namespace hb::vhdl
{

namespace
{

// Bounds on evaluation, so a runaway or recursive function is a clean "can't fold".
constexpr int max_call_depth = 32;
constexpr int max_steps = 100000;

using hb::common::to_lower;

struct evaluator {
    const const_eval_context &context;
    int depth = 0;
    int steps = 0;

    std::optional<long long> fold(const expr &e, const constant_view &known);
    std::optional<double> fold_real(const expr &e, const constant_view &known);
    std::optional<long long> call(const expr &e, const constant_view &known);
    std::optional<long long> attribute(const expr &e) const;

    // Runs `body`; `result` is set once a 'return' is reached. False means "can't evaluate".
    bool run(std::span<stmt *> body, constant_view &scope, std::optional<long long> &result);
    bool run_for(const stmt &s, constant_view &scope, std::optional<long long> &result);
};

std::optional<long long> checked_pow(long long base, long long exponent)
{
    // A negative exponent only makes sense for a real base (LRM 9.2.5).
    if (exponent < 0) {
        return std::nullopt;
    }
    if (base == 0 || base == 1) {
        return exponent == 0 ? 1 : base;
    }
    if (base == -1) {
        return exponent % 2 == 0 ? 1 : -1;
    }
    long long result = 1;
    for (long long i = 0; i < exponent; ++i) {
        if (__builtin_mul_overflow(result, base, &result)) {
            return std::nullopt;
        }
    }
    return result;
}

std::optional<long long> fold_binary(binary_op op, long long a, long long b)
{
    long long result = 0;
    bool divisible = b != 0 && (b != -1 || a != std::numeric_limits<long long>::min());
    switch (op) {
    case binary_op::ADD:
        return __builtin_add_overflow(a, b, &result) ? std::nullopt : std::optional(result);
    case binary_op::SUB:
        return __builtin_sub_overflow(a, b, &result) ? std::nullopt : std::optional(result);
    case binary_op::MUL:
        return __builtin_mul_overflow(a, b, &result) ? std::nullopt : std::optional(result);
    case binary_op::DIV:
        return divisible ? std::optional(a / b) : std::nullopt;
    case binary_op::REM:
        return divisible ? std::optional(a % b) : std::nullopt;
    case binary_op::MOD: {
        if (!divisible) {
            return std::nullopt;
        }
        long long r = a % b;
        return r != 0 && (r < 0) != (b < 0) ? r + b : r; // sign follows the right operand
    }
    case binary_op::EQ:
        return a == b ? 1 : 0;
    case binary_op::NEQ:
        return a != b ? 1 : 0;
    case binary_op::LT:
        return a < b ? 1 : 0;
    case binary_op::LTE:
        return a <= b ? 1 : 0;
    case binary_op::GT:
        return a > b ? 1 : 0;
    case binary_op::GTE:
        return a >= b ? 1 : 0;
    case binary_op::LOGICAL_AND:
        return (a != 0 && b != 0) ? 1 : 0;
    case binary_op::LOGICAL_OR:
        return (a != 0 || b != 0) ? 1 : 0;
    case binary_op::LOGICAL_XOR:
        return ((a != 0) != (b != 0)) ? 1 : 0;
    case binary_op::LOGICAL_NAND:
        return (a != 0 && b != 0) ? 0 : 1;
    case binary_op::LOGICAL_NOR:
        return (a != 0 || b != 0) ? 0 : 1;
    case binary_op::LOGICAL_XNOR:
        return ((a != 0) == (b != 0)) ? 1 : 0;
    case binary_op::POW:
        return checked_pow(a, b);
    case binary_op::CONCAT:
        return std::nullopt;
    }
    return std::nullopt; // unreachable
}

std::optional<long long> evaluator::attribute(const expr &e) const
{
    std::string name = to_lower(e.text);
    std::string attr = to_lower(e.callee);
    const std::vector<std::string> *specialized = context.unconstrained_names;
    if (!specialized ||
        std::find(specialized->begin(), specialized->end(), name) == specialized->end()) {
        if (e.a) {
            return context.prefix_bounds ? context.prefix_bounds(*e.a, attr) : std::nullopt;
        }
        return context.bounds ? context.bounds(name, attr) : std::nullopt;
    }
    if (attr == "length") {
        return context.unconstrained_width;
    }
    if (attr == "high") {
        return context.unconstrained_width - 1;
    }
    if (attr == "low") {
        return 0;
    }
    return std::nullopt;
}

std::optional<long long> evaluator::fold(const expr &e, const constant_view &known)
{
    if (++steps > max_steps) {
        return std::nullopt;
    }
    switch (e.kind) {
    case expr_kind::INT_LITERAL:
        return parse_int_literal(e.text);
    case expr_kind::NAME: {
        std::string lname = to_lower(e.text);
        if (lname == "true" || lname == "false") {
            return lname == "true" ? 1 : 0;
        }
        return known.get(lname);
    }
    case expr_kind::ATTRIBUTE:
        return attribute(e);
    case expr_kind::UNARY: {
        std::optional<long long> v = fold(*e.a, known);
        if (!v) {
            return std::nullopt;
        }
        if (e.uop == unary_op::LOGICAL_NOT) {
            return *v == 0 ? 1 : 0;
        }
        return fold_binary(binary_op::SUB, 0, *v);
    }
    case expr_kind::BINARY: {
        std::optional<long long> a = fold(*e.a, known);
        std::optional<long long> b = fold(*e.b, known);
        return a && b ? fold_binary(e.bop, *a, *b) : std::nullopt;
    }
    case expr_kind::CALL:
        return call(e, known);
    default:
        return std::nullopt;
    }
}

std::optional<long long> evaluator::call(const expr &e, const constant_view &known)
{
    std::string name = to_lower(e.callee);
    if (name == "integer" && e.args.size() == 1) {
        std::optional<double> v = fold_real(*e.args[0], known);
        // VHDL rounds to nearest, ties away from zero (LRM 9.2.4), as std::llround does.
        return v && std::abs(*v) < 1e18 ? std::optional<long long>(std::llround(*v)) : std::nullopt;
    }
    if (name == "boolean" && e.args.size() == 1) {
        return fold(*e.args[0], known);
    }
    if (!context.functions || depth >= max_call_depth) {
        return std::nullopt;
    }
    auto it = context.functions->find(name);
    if (it == context.functions->end() || it->second->params.size() != e.args.size()) {
        return std::nullopt;
    }
    const function_decl &f = *it->second;
    constant_view scope = known;
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        std::optional<long long> v = fold(*e.args[i], known);
        if (!v) {
            return std::nullopt;
        }
        scope.set(to_lower(f.params[i].name), *v);
    }
    // A local without a known initial value starts out unknown, hiding any outer name.
    for (const variable_decl &v : f.locals) {
        std::string local = to_lower(v.name);
        std::optional<long long> initial =
            v.default_value ? fold(*v.default_value, scope) : std::nullopt;
        scope.hide(local);
        if (initial) {
            scope.set(local, *initial);
        }
    }
    std::optional<long long> result;
    ++depth;
    bool ok = run(f.body, scope, result);
    --depth;
    return ok ? result : std::nullopt;
}

bool evaluator::run(std::span<stmt *> body, constant_view &scope, std::optional<long long> &result)
{
    for (const stmt *s : body) {
        if (result) {
            return true;
        }
        if (++steps > max_steps) {
            return false;
        }
        switch (s->kind) {
        case stmt_kind::RETURN_STMT:
            result = fold(*s->value, scope);
            return result.has_value();
        case stmt_kind::ASSIGN: {
            std::optional<long long> v = fold(*s->value, scope);
            if (!v || s->index || !s->field.empty() || s->target_expr) {
                return false;
            }
            scope.set(to_lower(s->target), *v);
            break;
        }
        case stmt_kind::IF_STMT:
            for (const if_branch &branch : s->branches) {
                if (branch.condition) {
                    std::optional<long long> c = fold(*branch.condition, scope);
                    if (!c) {
                        return false;
                    }
                    if (*c == 0) {
                        continue;
                    }
                }
                if (!run(branch.body, scope, result)) {
                    return false;
                }
                break;
            }
            break;
        case stmt_kind::FOR_LOOP:
            if (!run_for(*s, scope, result)) {
                return false;
            }
            break;
        default:
            return false;
        }
    }
    return true;
}

bool evaluator::run_for(const stmt &s, constant_view &scope, std::optional<long long> &result)
{
    if (!s.loop_range_attribute_base.empty() || !s.loop_first_bound_attribute_base.empty() ||
        !s.loop_second_bound_attribute_base.empty()) {
        return false;
    }
    auto bound = [&](const expr *general, std::string_view name,
                     int offset) -> std::optional<long long> {
        if (general) {
            return fold(*general, scope);
        }
        if (name.empty()) {
            return offset;
        }
        std::optional<long long> value = scope.get(to_lower(name));
        return value ? std::optional<long long>(*value + offset) : std::nullopt;
    };
    std::optional<long long> first =
        bound(s.loop_first_bound_expr, s.loop_first_bound_name, s.loop_first_bound);
    std::optional<long long> second =
        bound(s.loop_second_bound_expr, s.loop_second_bound_name, s.loop_second_bound);
    if (!first || !second) {
        return false;
    }
    std::string var = to_lower(s.loop_var);
    long long step = s.loop_ascending ? 1 : -1;
    for (long long i = *first; s.loop_ascending ? i <= *second : i >= *second; i += step) {
        if (++steps > max_steps) {
            return false;
        }
        scope.set(var, i);
        if (!run(s.body, scope, result)) {
            return false;
        }
        if (result) {
            break;
        }
    }
    return true;
}

// The ieee.math_real side: a narrow real-valued mirror of fold(), e.g.
// "integer(ceil(log2(real(DEPTH))))". Every value ends at 'integer(..)'.
std::optional<double> evaluator::fold_real(const expr &e, const constant_view &known)
{
    switch (e.kind) {
    case expr_kind::UNARY: {
        if (e.uop != unary_op::NEGATE) {
            return std::nullopt;
        }
        std::optional<double> v = fold_real(*e.a, known);
        return v ? std::optional<double>(-*v) : std::nullopt;
    }
    case expr_kind::BINARY: {
        std::optional<double> a = fold_real(*e.a, known);
        std::optional<double> b = fold_real(*e.b, known);
        if (!a || !b) {
            return std::nullopt;
        }
        switch (e.bop) {
        case binary_op::ADD:
            return *a + *b;
        case binary_op::SUB:
            return *a - *b;
        case binary_op::MUL:
            return *a * *b;
        case binary_op::DIV:
            return *b != 0.0 ? std::optional<double>(*a / *b) : std::nullopt;
        default:
            return std::nullopt;
        }
    }
    case expr_kind::CALL: {
        if (e.args.size() != 1) {
            return std::nullopt;
        }
        std::string callee = to_lower(e.callee);
        if (callee == "real") {
            std::optional<long long> v = fold(*e.args[0], known);
            return v ? std::optional<double>(static_cast<double>(*v)) : std::nullopt;
        }
        std::optional<double> v = fold_real(*e.args[0], known);
        if (!v) {
            return std::nullopt;
        }
        if (callee == "ceil") {
            return std::ceil(*v);
        }
        if (callee == "floor") {
            return std::floor(*v);
        }
        if (callee == "sqrt") {
            return *v >= 0.0 ? std::optional<double>(std::sqrt(*v)) : std::nullopt;
        }
        if (callee == "log2") {
            return *v > 0.0 ? std::optional<double>(std::log2(*v)) : std::nullopt;
        }
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

} // namespace

int parse_int_literal(std::string_view spelling)
{
    std::string digits;
    digits.reserve(spelling.size());
    for (char c : spelling) {
        if (c != '_') {
            digits.push_back(c);
        }
    }
    int value = 0;
    // NOLINTNEXTLINE(*-pointer-arithmetic)
    std::from_chars(digits.data(), digits.data() + digits.size(), value);
    return value;
}

std::optional<long long> constant_view::get(const std::string &name) const
{
    if (auto it = own_.find(name); it != own_.end()) {
        return it->second;
    }
    if (hidden_.contains(name)) {
        return std::nullopt;
    }
    if (base_) {
        if (auto it = base_->find(name); it != base_->end()) {
            return it->second;
        }
    }
    return lookup_ ? lookup_(name) : std::nullopt;
}

void constant_view::set(const std::string &name, long long value)
{
    hidden_.erase(name);
    own_[name] = value;
}

void constant_view::hide(const std::string &name)
{
    own_.erase(name);
    hidden_.insert(name);
}

std::optional<long long> fold_const_expr(const expr &e, const constant_view &known,
                                         const const_eval_context &context)
{
    evaluator ev{context};
    return ev.fold(e, known);
}

} // namespace hb::vhdl
