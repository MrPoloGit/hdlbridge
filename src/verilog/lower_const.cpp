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

bool bit_operator_of(std::string_view text, hb::ir::binary_op &out)
{
    using hb::ir::binary_op;
    static const std::map<std::string_view, binary_op> table = {
        {"<<", binary_op::SHL},       {">>", binary_op::SHR_ZERO},   {"&", binary_op::LOGICAL_AND},
        {"|", binary_op::LOGICAL_OR}, {"^", binary_op::LOGICAL_XOR},
    };
    auto found = table.find(text);
    if (found == table.end()) {
        return false;
    }
    out = found->second;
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
    if (e.kind == expr_kind::FILL) {
        return true;
    }
    if (e.kind == expr_kind::BIT_SELECT || e.kind == expr_kind::UP_SELECT) {
        return e.a->kind == expr_kind::NAME && is_constant_expression(*e.a) &&
               is_constant_expression(*e.b);
    }
    if (e.kind == expr_kind::CALL) {
        return constant_body(e) && std::ranges::all_of(e.args, [this](const expr *arg) {
                   return is_constant_expression(*arg);
               });
    }
    if (e.kind != expr_kind::NUMBER && e.kind != expr_kind::STRING && e.kind != expr_kind::UNARY &&
        e.kind != expr_kind::CAST && e.kind != expr_kind::BINARY && e.kind != expr_kind::TERNARY &&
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

// A number, a string or a fill such as '1.
amount lowerer::evaluate_literal(const expr &e)
{
    if (e.kind == expr_kind::FILL) {
        if (e.bits.front() != '0' && e.bits.front() != '1') {
            error(e.loc, "a constant used as a number can't hold x or z");
        }
        return constant_amount(e.bits.front() == '1' ? -1 : 0); // cut to its width by the user
    }
    if (e.bits.size() > 63 &&
        e.bits.substr(0, e.bits.size() - 63).find('1') != std::string_view::npos) {
        error(e.loc, "this constant doesn't fit 64 bits");
    }
    if (e.bits.find_first_of("xz") != std::string_view::npos) {
        error(e.loc, "a constant used as a number can't hold x or z");
    }
    return constant_amount(bits_value(e.bits, e.is_signed));
}

amount lowerer::evaluate_name(const expr &e)
{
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

amount lowerer::evaluate(const expr &e)
{
    if (e.kind == expr_kind::NUMBER || e.kind == expr_kind::STRING || e.kind == expr_kind::FILL) {
        return evaluate_literal(e);
    }
    if (e.kind == expr_kind::CAST) {
        return evaluate_cast(e);
    }
    if ((e.kind == expr_kind::BIT_SELECT || e.kind == expr_kind::UP_SELECT) &&
        is_constant_expression(e)) {
        return evaluate_select(e);
    }
    if (e.kind == expr_kind::CALL && constant_body(e)) {
        binding names(symbols_);
        bind_arguments(e, names);
        return evaluate(*constant_body(e));
    }
    if (e.kind == expr_kind::NAME) {
        return evaluate_name(e);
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

const expr *lowerer::constant_body(const expr &call) const
{
    auto found = routines_.find(call.text);
    if (found == routines_.end() || !found->second->is_function || !found->second->body ||
        !found->second->locals.empty() || found->second->ports.size() != call.args.size()) {
        return nullptr;
    }
    const stmt &body = *found->second->body;
    if (body.kind == stmt_kind::RETURN) {
        return body.value;
    }
    bool is_result = body.kind == stmt_kind::ASSIGN && body.target->kind == expr_kind::NAME &&
                     body.target->text == call.text;
    return is_result ? body.value : nullptr;
}

// Each argument of a constant function stands for the constant it was given.
void lowerer::bind_arguments(const expr &call, binding &names)
{
    const routine &r = *routines_.at(call.text);
    std::vector<symbol> made;
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        symbol s;
        declare_range(s, *r.ports[i]);
        s.kind = symbol_kind::LOCALPARAM;
        // Named by what was passed: unknowns in the body are told apart by how they are
        // written, and two calls must not share one.
        s.name = keep(std::format("{}={}", r.ports[i]->name, expression_key(*call.args[i])));
        s.is_signed = r.ports[i]->is_signed;
        s.is_integer = r.ports[i]->kind == net_kind::INTEGER;
        s.value = evaluate(*call.args[i]); // in the caller's names
        s.tree = integer_tree(*call.args[i]);
        made.push_back(s);
    }
    for (std::size_t i = 0; i < made.size(); ++i) {
        names.bind(r.ports[i]->name, made[i]);
    }
}

// A bit, or 'base +: width' bits, of a constant.
amount lowerer::evaluate_select(const expr &e)
{
    const symbol *s = find(e.a->text);
    amount whole = evaluate(*e.a);
    amount at = evaluate(*e.b);
    long long width = e.kind == expr_kind::UP_SELECT ? evaluate(*e.c).value : 1;
    long long low = at.value - (s ? s->lsb.value : 0);
    bool known = s && s->width.is_constant() && s->width.value <= 63 && low >= 0 && low < 63 &&
                 width > 0 && width < 63;
    long long value = known ? (whole.value >> low) & ((1LL << width) - 1) : 0;
    // A constant too wide to be a number leaves the result unknown until elaboration.
    return known && whole.is_constant() && at.is_constant() ? constant_amount(value)
                                                            : opaque(e, value);
}

hb::ir::expr *lowerer::select_tree(const expr &e)
{
    const symbol *s = find(e.a->text);
    auto *made = arena_.make<hb::ir::expr>();
    made->a = integer_tree(*e.a);
    hb::ir::expr *at = integer_tree(*e.b);
    if (s && s->lsb.value != 0) {
        at = integer_binary(hb::ir::binary_op::SUB, at, integer_constant(s->lsb.value));
    }
    if (e.kind == expr_kind::BIT_SELECT) {
        made->kind = hb::ir::expr_kind::INDEX;
        made->b = at;
    } else {
        made->kind = hb::ir::expr_kind::SLICE;
        made->slice_lo_expr = at;
        made->indexed_width = static_cast<int>(evaluate(*e.c).value);
    }
    return made;
}

// A constant cut to the cast's width. One that depends on a parameter is left as it is, and
// elaboration checks that it fits.
amount lowerer::evaluate_cast(const expr &e)
{
    expression_type type = self_type(e);
    amount value = evaluate(*e.b);
    // At 32 bits and more nothing a parameter holds is cut, and Verilog can't write the bound.
    if (!type.width.is_constant() || type.width.value >= 63 ||
        (type.width.value >= 31 && !value.is_constant())) {
        return value;
    }
    long long span = 1LL << type.width.value;
    if (!value.is_constant()) {
        if (region_ == &body_) { // in a generate loop the value uses its genvar
            require(hb::ir::binary_op::LT, value,
                    constant_amount(type.is_signed ? span / 2 : span));
        }
        return value;
    }
    long long cut = value.value & (span - 1);
    cut -= type.is_signed && cut >= span / 2 ? span : 0;
    return constant_amount(cut);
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
    if (e.kind == expr_kind::STRING) { // its bits: a decimal this long would be cut
        auto *bits = arena_.make<hb::ir::expr>();
        bits->kind = hb::ir::expr_kind::BIT_VECTOR_CONST;
        bits->text = e.bits;
        return bits;
    }
    if (e.kind == expr_kind::NUMBER || e.kind == expr_kind::FILL) {
        return integer_constant(evaluate(e).value);
    }
    if (e.kind == expr_kind::CAST) {
        return integer_tree(*e.b);
    }
    if ((e.kind == expr_kind::BIT_SELECT || e.kind == expr_kind::UP_SELECT) &&
        is_constant_expression(e)) {
        // VHDL slices the constant itself, and reads the slice as a number where one is needed.
        return options_.keeps_verilog ? select_tree(e) : lower_select(e);
    }
    if (e.kind == expr_kind::CALL && constant_body(e)) {
        binding names(symbols_);
        bind_arguments(e, names);
        return integer_tree(*constant_body(e));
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
    using hb::ir::binary_op;
    if (e.kind == expr_kind::UNARY) {
        if (e.text == "+") {
            return integer_tree(*e.a);
        }
        if (e.text == "!") {
            return integer_binary(binary_op::EQ, integer_tree(*e.a), integer_constant(0));
        }
        auto *negated = arena_.make<hb::ir::expr>();
        negated->kind = hb::ir::expr_kind::UNARY;
        negated->uop = hb::ir::unary_op::NEGATE;
        negated->a = integer_tree(*e.a);
        if (e.text == "~") { // two's complement: '~x' is '-x - 1'
            return integer_binary(binary_op::SUB, negated, integer_constant(1));
        }
        if (e.text != "-") {
            error(e.loc, std::format("'{}' of a parameter isn't supported here", e.text));
        }
        return negated;
    }
    binary_op op = binary_op::ADD;
    if (!operator_of(e.text, op) && !bit_operator_of(e.text, op)) {
        error(e.loc, std::format("'{}' of a parameter isn't supported here", e.text));
    }
    // A string, or anything else wider than a VHDL integer, is compared as the vector it is.
    auto is_wide = [this](const expr &side) {
        expression_type type = self_type(side);
        return type.width.value > (type.is_signed ? 32 : 31);
    };
    // A single bit is compared as one too: a conversion to integer is not static in VHDL.
    auto is_one_bit = [this](const expr &side) { return self_type(side).width.value == 1; };
    bool is_equality = op == binary_op::EQ || op == binary_op::NEQ;
    if (is_equality && !options_.keeps_verilog &&
        (is_wide(*e.a) || is_wide(*e.b) || is_one_bit(*e.a) || is_one_bit(*e.b))) {
        return lower_own(e);
    }
    hb::ir::expr *a = integer_tree(*e.a);
    hb::ir::expr *b = integer_tree(*e.b);
    // '&&' of 2 and 1 is 1 where '&' gives 0: each side is first asked whether it is zero.
    if (e.text == "&&" || e.text == "||") {
        a = integer_binary(binary_op::NEQ, a, integer_constant(0));
        b = integer_binary(binary_op::NEQ, b, integer_constant(0));
    }
    return integer_binary(op, a, b);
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

// The bits of '~x', or of '-x', which is one more.
std::string_view lowerer::complemented(std::string_view bits, bool is_negation)
{
    std::string out(bits);
    for (char &bit : out) {
        bit = bit == '1' ? '0' : '1';
    }
    for (std::size_t i = out.size(); is_negation && i-- > 0;) {
        is_negation = out[i] == '1';
        out[i] = is_negation ? '0' : '1';
    }
    return keep(out);
}

} // namespace hb::verilog
