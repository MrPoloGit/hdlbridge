// vhdl_expr.cpp - expressions and the conversions between VHDL types.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_writer.hpp"

#include <algorithm>
#include <charconv>
#include <format>

namespace hb::emit
{

namespace
{

using hb::ir::binary_op;
using hb::ir::expr;
using hb::ir::expr_kind;
using hb::ir::unary_op;

bool is_comparison(const expr &e)
{
    return e.kind == expr_kind::BINARY &&
           (e.bop == binary_op::EQ || e.bop == binary_op::NEQ || e.bop == binary_op::LT ||
            e.bop == binary_op::LTE || e.bop == binary_op::GT || e.bop == binary_op::GTE);
}

bool is_logic_op(const expr &e)
{
    return e.kind == expr_kind::BINARY &&
           (e.bop == binary_op::LOGICAL_AND || e.bop == binary_op::LOGICAL_OR ||
            e.bop == binary_op::LOGICAL_XOR || e.bop == binary_op::LOGICAL_XNOR);
}

// Whether an integer tree is a condition, as VHDL's 'and', 'or' and 'xor' need both sides to be.
bool is_truth(const expr &e)
{
    bool is_not = e.kind == expr_kind::UNARY && e.uop == unary_op::LOGICAL_NOT;
    return is_comparison(e) || is_not || (is_logic_op(e) && is_truth(*e.a) && is_truth(*e.b));
}

std::string_view operator_text(binary_op op)
{
    switch (op) {
    case binary_op::ADD:
        return "+";
    case binary_op::SUB:
        return "-";
    case binary_op::MUL:
        return "*";
    case binary_op::DIV:
        return "/";
    case binary_op::REM:
        return "rem";
    case binary_op::EQ:
        return "=";
    case binary_op::NEQ:
        return "/=";
    case binary_op::LT:
        return "<";
    case binary_op::LTE:
        return "<=";
    case binary_op::GT:
        return ">";
    case binary_op::GTE:
        return ">=";
    case binary_op::LOGICAL_AND:
        return "and";
    case binary_op::LOGICAL_OR:
        return "or";
    case binary_op::LOGICAL_XOR:
        return "xor";
    case binary_op::LOGICAL_XNOR:
        return "xnor";
    case binary_op::LOGICAL_NAND:
        return "nand";
    case binary_op::LOGICAL_NOR:
        return "nor";
    case binary_op::POW:
        return "**";
    case binary_op::SHL:
    case binary_op::SHR:
    case binary_op::SHR_ZERO:
    case binary_op::CONCAT:
        break;
    }
    return "";
}

// Whether the integer written as `number` is a value of `other`'s type, for every parameter.
bool fits(const std::string &number, const expr &other, bool is_signed)
{
    if (other.width_expr || other.width > 62) {
        return false;
    }
    long long value = std::stoll(number);
    long long limit = 1LL << (is_signed ? other.width - 1 : other.width);
    return value < limit && value >= (is_signed ? -limit : 0);
}

} // namespace

std::string vhdl_writer::use_helper(std::string_view helper)
{
    helpers_.insert(std::string(helper));
    return std::string(helper.substr(0, helper.find(':')));
}

std::string vhdl_writer::width_text(const expr &e)
{
    return e.width_expr ? integer(*e.width_expr) : std::to_string(e.width);
}

// The type `e` comes out as when nothing asks for another.
rep vhdl_writer::natural_rep(const expr &e) const
{
    if (e.kind == expr_kind::NAME) {
        auto found = signals_.find(e.text);
        return found == signals_.end() ? rep::VEC : found->second.kind;
    }
    if (is_bit(e)) {
        return rep::BIT;
    }
    if (e.kind == expr_kind::INDEX) {
        return natural_rep(*e.a);
    }
    if (e.kind == expr_kind::SLICE) {
        return natural_rep(*e.a);
    }
    if (e.kind == expr_kind::RESIZE) {
        return e.is_signed ? rep::SGN : rep::UNS;
    }
    if (e.kind == expr_kind::CALL) {
        const hb::ir::function *f = function_named(e.text);
        return f ? rep_of(f->return_type) : rep::SGN;
    }
    if (e.kind == expr_kind::COND) {
        const expr &side = e.b->kind == expr_kind::BIT_VECTOR_CONST ? *e.c : *e.b;
        return natural_rep(side);
    }
    if (e.kind == expr_kind::UNARY) {
        return e.uop == unary_op::NEGATE ? rep::SGN : natural_rep(*e.a);
    }
    if (e.kind != expr_kind::BINARY) {
        return rep::VEC;
    }
    if (e.bop == binary_op::SHL || e.bop == binary_op::SHR) {
        return e.bop == binary_op::SHR && e.is_signed ? rep::SGN : rep::UNS;
    }
    if (is_logic_op(e)) {
        bool is_left_literal = e.a->kind == expr_kind::BIT_VECTOR_CONST;
        rep a = natural_rep(is_left_literal ? *e.b : *e.a);
        rep b = e.b->kind == expr_kind::BIT_VECTOR_CONST ? a : natural_rep(*e.b);
        return a == b ? a : rep::VEC;
    }
    if (e.bop == binary_op::CONCAT) {
        return rep::VEC;
    }
    return e.is_signed ? rep::SGN : rep::UNS;
}

rendered vhdl_writer::convert(rendered from, rep want, const expr &e)
{
    if (from.kind == want) {
        return from;
    }
    if (from.kind == rep::BIT) {
        return {std::format("{}'(0 => {})", type_name(want), from.text), want, true};
    }
    if (want == rep::BIT) {
        if (e.kind == expr_kind::NAME) {
            auto found = signals_.find(e.text);
            int low = found == signals_.end() ? 0 : found->second.low;
            return {std::format("{}({})", from.text, low), rep::BIT, true};
        }
        std::string vector =
            from.kind == rep::VEC ? from.text : std::format("std_logic_vector({})", from.text);
        return {std::format("{}({})", use_helper("hb_lsb"), vector), rep::BIT, true};
    }
    return {std::format("{}({})", type_name(want), from.text), want, true};
}

std::string vhdl_writer::value(const expr &e, rep want)
{
    return convert(natural(e, want), want, e).text;
}

// `want` only guides literals, concatenations and the like, whose type isn't fixed.
rendered vhdl_writer::natural(const expr &e, rep want)
{
    switch (e.kind) {
    case expr_kind::NAME:
        return name_value(e, want);
    case expr_kind::BIT_VECTOR_CONST:
        return literal(e, want);
    case expr_kind::UNARY:
        return unary_value(e, want);
    case expr_kind::BINARY:
        return binary_value(e, want);
    case expr_kind::RESIZE:
        return resized(e);
    case expr_kind::SLICE:
    case expr_kind::INDEX:
        return selected(e);
    case expr_kind::REPLICATE:
        return replication(e, want);
    case expr_kind::COND: {
        rep kind = is_bit(e) ? rep::BIT : natural_rep(e);
        std::string helper = use_helper(std::format("hb_if:{}", type_name(kind)));
        // The helper is overloaded, so a literal has to name its type.
        auto side = [&](const expr &part) {
            return typed(convert(natural(part, kind), kind, part), part).text;
        };
        return {std::format("{}({}, {}, {})", helper, condition(*e.a), side(*e.b), side(*e.c)),
                kind, true};
    }
    case expr_kind::CALL:
        if (e.text == "$clog2") {
            std::string bits = std::format("to_signed({}({}), {})", use_helper("hb_clog2"),
                                           integer(*e.args[0]), width_text(e));
            return convert({bits, rep::SGN, true}, is_bit(e) ? rep::BIT : want, e);
        }
        if (const hb::ir::function *f = function_named(e.text)) {
            return {call_text(e), rep_of(f->return_type), true};
        }
        break;
    case expr_kind::INT_CONST:
    case expr_kind::BIT_CONST:
    case expr_kind::STRING_CONST:
    case expr_kind::FILL:
    case expr_kind::SIGNED_CAST:
    case expr_kind::SIZE_CAST:
    case expr_kind::FIELD:
    case expr_kind::RECORD_CONSTRUCT:
    case expr_kind::PATTERN:
        break;
    }
    // An integer used as bits.
    std::string bits = e.width == 0 ? std::format("to_signed({}, 32)", integer(e))
                                    : integer_bits(e, integer(e), e);
    return convert({bits, rep::SGN, true}, is_bit(e) ? rep::BIT : want, e);
}

// The integer 'value' as the bits of 'sized'. Verilog keeps the low ones; 'to_signed' does too,
// but warns when the number doesn't fit, so only one known to fit is converted directly.
std::string vhdl_writer::integer_bits(const expr &from, const std::string &value, const expr &sized)
{
    std::string width = width_text(sized);
    bool fits = !sized.width_expr && sized.width >= 32;
    if (from.kind == expr_kind::INT_CONST && !sized.width_expr && sized.width > 1) {
        long long number = 0;
        const char *end = from.text.data() + from.text.size();
        if (std::from_chars(from.text.data(), end, number).ec == std::errc{}) {
            long long limit = 1LL << std::min(sized.width - 1, 62);
            fits = fits || (number >= -limit && number < limit);
        }
    }
    if (fits) {
        return std::format("to_signed({}, {})", value, width);
    }
    return std::format("{}(to_signed({}, 32), {})", use_helper("hb_fit"), value, width);
}

rendered vhdl_writer::name_value(const expr &e, rep want)
{
    auto found = signals_.find(e.text);
    if (found != signals_.end() && found->second.is_integer) {
        std::string bits = integer_bits(e, names_.ref(e.text), e);
        return convert({bits, rep::SGN, true}, want, e);
    }
    rep kind = found == signals_.end() ? rep::VEC : found->second.kind;
    return {names_.ref(e.text), kind, true};
}

rendered vhdl_writer::literal(const expr &e, rep want)
{
    std::string bits(e.text);
    for (char &c : bits) {
        if (c == 'x' || c == 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    if (want == rep::BIT) {
        return {std::format("'{}'", bits.back()), rep::BIT, true};
    }
    if (e.width_expr) {
        std::string width = width_text(e);
        if (bits.find_first_not_of(bits.front()) == std::string::npos) {
            return {
                std::format("{}'({} - 1 downto 0 => '{}')", type_name(want), width, bits.front()),
                want, true};
        }
        std::string small = small_number(e, e.is_signed);
        if (small.starts_with('-')) {
            std::string number = std::format("to_signed({}, {})", small, width);
            return convert({number, rep::SGN, true}, want, e);
        }
        rep kind = small.empty() && e.is_signed ? rep::SGN : rep::UNS;
        // 'resize' keeps a signed number's sign when cutting, where Verilog keeps the low bits.
        std::string number;
        if (!small.empty()) {
            number = std::format("to_unsigned({}, {})", small, width);
        } else if (kind == rep::SGN) {
            number = std::format("{}(signed'(\"{}\"), {})", use_helper("hb_fit"), bits, width);
        } else {
            number = std::format("resize(unsigned'(\"{}\"), {})", bits, width);
        }
        return convert({number, kind, true}, want, e);
    }
    bool is_plain = bits.find_first_not_of("01") == std::string::npos;
    if (!is_plain || bits.size() < 8 || bits.size() % 4 != 0) {
        return {std::format("\"{}\"", bits), want, true};
    }
    std::string hex;
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        int digit = 0;
        for (std::size_t j = i; j < i + 4; ++j) {
            digit = digit * 2 + (bits[j] - '0');
        }
        hex += std::string_view("0123456789ABCDEF").at(static_cast<std::size_t>(digit));
    }
    return {std::format("x\"{}\"", hex), want, true};
}

// A literal as a VHDL integer, or "" if it is too big or has x or z.
std::string vhdl_writer::small_number(const expr &e, bool is_signed)
{
    std::string_view bits = e.text;
    if (e.kind != expr_kind::BIT_VECTOR_CONST ||
        bits.find_first_not_of("01") != std::string_view::npos) {
        return {};
    }
    bool is_negative = is_signed && bits.front() == '1';
    char sign = is_negative ? '1' : '0';
    std::size_t first = bits.find_first_not_of(sign);
    std::string_view significant =
        first == std::string_view::npos ? std::string_view{} : bits.substr(first);
    if (significant.size() > 30) {
        return {};
    }
    long long result = is_negative ? -1 : 0;
    for (char c : significant) {
        result = result * 2 + (c - '0');
    }
    return std::to_string(result);
}

// A string literal alone has no type, so under a unary operator it is qualified.
rendered vhdl_writer::typed(rendered operand, const expr &e)
{
    if (e.kind == expr_kind::BIT_VECTOR_CONST && operand.kind != rep::BIT) {
        operand.text = std::format("{}'({})", type_name(operand.kind), operand.text);
    }
    return operand;
}

rendered vhdl_writer::unary_value(const expr &e, rep want)
{
    if (e.uop == unary_op::LOGICAL_NOT) {
        rep kind = is_bit(e) ? rep::BIT : natural_rep(*e.a);
        if (!is_bit(e) && e.a->kind == expr_kind::BIT_VECTOR_CONST) {
            kind = want;
        }
        rendered operand = typed(convert(natural(*e.a, kind), kind, *e.a), *e.a);
        return {"not " + operand.operand(), kind, false};
    }
    if (e.uop == unary_op::NEGATE) {
        rendered operand = typed(convert(natural(*e.a, rep::SGN), rep::SGN, *e.a), *e.a);
        return {"-" + operand.operand(), rep::SGN, false};
    }
    std::string_view op = "xor";
    if (e.uop == unary_op::REDUCE_AND) {
        op = "and";
    } else if (e.uop == unary_op::REDUCE_OR) {
        op = "or";
    }
    rep kind = natural_rep(*e.a);
    if (style_.vhdl93) { // no reduction operators
        rendered vector = convert(natural(*e.a, kind), rep::VEC, *e.a);
        std::string helper = use_helper(std::format("hb_{}", op));
        return {std::format("{}({})", helper, vector.text), rep::BIT, true};
    }
    rendered operand = typed(convert(natural(*e.a, kind), kind, *e.a), *e.a);
    return {std::format("({} {})", op, operand.operand()), rep::BIT, true};
}

rendered vhdl_writer::binary_value(const expr &e, rep want)
{
    if (is_comparison(e)) {
        return comparison(e, false);
    }
    if (is_logic_op(e)) {
        return bit_operation(e, want);
    }
    if (e.bop == binary_op::SHL || e.bop == binary_op::SHR) {
        return shift(e);
    }
    if (e.bop == binary_op::CONCAT) {
        return concatenation(e, want);
    }
    return arithmetic(e);
}

rendered vhdl_writer::bit_operation(const expr &e, rep want)
{
    rep kind = is_bit(e) ? rep::BIT : natural_rep(e);
    bool are_both_literals =
        e.a->kind == expr_kind::BIT_VECTOR_CONST && e.b->kind == expr_kind::BIT_VECTOR_CONST;
    if (!is_bit(e) && are_both_literals) {
        kind = want;
    }
    rendered a = convert(natural(*e.a, kind), kind, *e.a);
    rendered b = convert(natural(*e.b, kind), kind, *e.b);
    a = are_both_literals ? typed(a, *e.a) : a; // else a reduction of the two is ambiguous
    // 'a and b and c' needs no parentheses; mixed operators do.
    bool is_same_left = is_logic_op(*e.a) && e.a->bop == e.bop &&
                        (e.bop == binary_op::LOGICAL_AND || e.bop == binary_op::LOGICAL_OR);
    std::string left = is_same_left ? a.text : a.operand();
    return {std::format("{} {} {}", left, operator_text(e.bop), b.operand()), kind, false};
}

rendered vhdl_writer::arithmetic(const expr &e)
{
    rep kind = e.is_signed ? rep::SGN : rep::UNS;
    // numeric_std takes a plain integer on one side.
    std::string right = small_number(*e.b, e.is_signed);
    std::string left = right.empty() ? small_number(*e.a, e.is_signed) : std::string{};
    if (e.bop == binary_op::MUL) {
        right.clear(); // the product's width comes from both operands
        left.clear();
    }
    bool is_negative_allowed = e.is_signed;
    if (!is_negative_allowed && right.starts_with('-')) {
        right.clear();
    }
    std::string a = left.empty() ? operand_beside(*e.a, kind, *e.b, !right.empty()) : left;
    std::string b = right.empty() ? operand_beside(*e.b, kind, *e.a, !left.empty()) : right;
    b = b.starts_with('-') ? "(" + b + ")" : b; // no sign may follow an operator
    std::string text = std::format("{} {} {}", a, operator_text(e.bop), b);
    if (e.bop != binary_op::MUL) {
        return {text, kind, false};
    }
    if (kind == rep::UNS) {
        return {std::format("resize({}, {})", text, width_text(e)), kind, true};
    }
    // Cutting a signed product must keep its low bits, so it is resized as unsigned.
    return {std::format("signed(resize(unsigned({}), {}))", text, width_text(e)), kind, true};
}

// One side of an operator: a literal is qualified when the other side fixes no type either.
std::string vhdl_writer::operand_beside(const expr &side, rep kind, const expr &other,
                                        bool is_other_number)
{
    rendered r = convert(natural(side, kind), kind, side);
    if (is_other_number || other.kind == expr_kind::BIT_VECTOR_CONST) {
        r = typed(r, side);
    }
    return r.operand();
}

// As a test ('a = b') or as a std_logic value ('a ?= b').
rendered vhdl_writer::comparison(const expr &e, bool is_boolean)
{
    rep kind = e.is_signed ? rep::SGN : rep::UNS;
    bool is_equality = e.bop == binary_op::EQ || e.bop == binary_op::NEQ;
    if (is_bit(*e.a) && is_equality) {
        kind = rep::BIT;
    } else if (is_equality) {
        rep a = e.a->kind == expr_kind::BIT_VECTOR_CONST ? natural_rep(*e.b) : natural_rep(*e.a);
        rep b = e.b->kind == expr_kind::BIT_VECTOR_CONST ? a : natural_rep(*e.b);
        if (a == rep::VEC && b == rep::VEC) {
            kind = rep::VEC;
        }
    }
    // A literal compared with a parameter-sized signal: only numbers compare across widths.
    if (e.a->width != e.b->width || (e.a->width_expr == nullptr) != (e.b->width_expr == nullptr)) {
        kind = e.is_signed ? rep::SGN : rep::UNS;
    }
    bool is_numeric = kind == rep::UNS || kind == rep::SGN;
    auto number = [&](const expr &side) {
        std::string text = is_numeric ? small_number(side, e.is_signed) : std::string{};
        return !e.is_signed && text.starts_with('-') ? std::string{} : text;
    };
    std::string right = number(*e.b);
    std::string left = right.empty() ? number(*e.a) : std::string{};
    std::string a = left.empty() ? operand_beside(*e.a, kind, *e.b, !right.empty()) : left;
    std::string b = right.empty() ? operand_beside(*e.b, kind, *e.a, !left.empty()) : right;
    // '?=' and its kin cut an integer to the vector's width, where '=' compares the values. So
    // they take one only when it surely fits; VHDL-93 has none of them at all.
    bool is_cut = (!right.empty() && !fits(right, *e.a, e.is_signed)) ||
                  (!left.empty() && !fits(left, *e.b, e.is_signed));
    // Nor can GHDL's synthesis work out '?=' where VHDL wants a static value.
    if (!is_boolean && (style_.vhdl93 || is_cut || is_static_)) {
        std::string test = std::format("{} {} {}", a, operator_text(e.bop), b);
        return {std::format("{}({})", use_helper("hb_bit"), test), rep::BIT, true};
    }
    std::string op = std::format("{}{}", is_boolean ? "" : "?", operator_text(e.bop));
    return {std::format("{} {} {}", a, op, b), rep::BIT, false};
}

rendered vhdl_writer::shift(const expr &e)
{
    bool is_left = e.bop == binary_op::SHL;
    rep kind = !is_left && e.is_signed ? rep::SGN : rep::UNS;
    rendered operand = typed(convert(natural(*e.a, kind), kind, *e.a), *e.a);
    std::string count = small_number(*e.b, false);
    if (count.empty()) {
        std::string amount = convert(natural(*e.b, rep::UNS), rep::UNS, *e.b).text;
        count = e.b->width > 30 ? std::format("{}({})", use_helper("hb_amount"), amount)
                                : std::format("to_integer({})", amount);
    }
    return {std::format("{}({}, {})", is_left ? "shift_left" : "shift_right", operand.text, count),
            kind, true};
}

rendered vhdl_writer::concatenation(const expr &e, rep want)
{
    rep kind = want == rep::BIT ? rep::VEC : want;
    std::vector<const expr *> parts;
    auto flatten = [&parts](const auto &self, const expr &part) -> void {
        if (part.kind == expr_kind::BINARY && part.bop == binary_op::CONCAT) {
            self(self, *part.a);
            self(self, *part.b);
        } else {
            parts.push_back(&part);
        }
    };
    flatten(flatten, e);
    std::string text;
    for (const expr *part : parts) {
        rep part_kind = is_bit(*part) ? rep::BIT : kind;
        rendered r = convert(natural(*part, part_kind), part_kind, *part);
        text += (text.empty() ? "" : " & ") + r.operand();
    }
    // Qualified, since '&' alone could make any array type.
    return {std::format("{}'({})", type_name(kind), text), kind, true};
}

rendered vhdl_writer::replication(const expr &e, rep want)
{
    rep kind = want == rep::BIT ? rep::VEC : want;
    std::string count = e.b ? integer(*e.b) : std::to_string(e.replicate_count);
    if (is_bit(*e.a)) {
        std::string bit = value(*e.a, rep::BIT);
        return {std::format("{}'({} - 1 downto 0 => {})", type_name(kind), count, bit), kind, true};
    }
    std::string part = convert(natural(*e.a, kind), kind, *e.a).operand();
    if (e.b) { // as many as the parameters say, not as many as at their defaults
        std::string helper = use_helper(std::format("hb_repeat:{}", type_name(kind)));
        return {std::format("{}({}, {})", helper, part, count), kind, true};
    }
    std::string text = part;
    for (int i = 1; i < e.replicate_count; ++i) {
        text += " & " + part;
    }
    return {std::format("{}'({})", type_name(kind), text), kind, true};
}

rendered vhdl_writer::resized(const expr &e)
{
    const expr &from = *e.a;
    if (from.width == 0 && !from.width_expr) { // an integer used as bits
        std::string bits = integer_bits(from, integer(from), e);
        rendered result{bits, rep::SGN, true};
        return is_bit(e) ? convert(result, rep::BIT, e) : result;
    }
    auto found = from.kind == expr_kind::NAME ? signals_.find(from.text) : signals_.end();
    if (found != signals_.end() && found->second.is_integer) {
        std::string bits = integer_bits(from, names_.ref(from.text), e);
        rendered result{bits, rep::SGN, true};
        return is_bit(e) ? convert(result, rep::BIT, e) : result;
    }
    bool is_plain_name = found != signals_.end() && found->second.low == 0;
    if (is_bit(e)) {
        rendered source = convert(natural(from, rep::VEC), rep::VEC, from);
        if (is_plain_name) {
            return {names_.ref(from.text) + "(0)", rep::BIT, true};
        }
        return {std::format("{}({})", use_helper("hb_lsb"), source.text), rep::BIT, true};
    }
    std::string width = width_text(e);
    if (is_bit(from)) {
        std::string bit = value(from, rep::BIT);
        if (e.is_signed) {
            return {std::format("signed'({} - 1 downto 0 => {})", width, bit), rep::SGN, true};
        }
        return {std::format("resize(unsigned'(0 => {}), {})", bit, width), rep::UNS, true};
    }
    bool is_narrower = e.width < from.width;
    // A slice only cuts, so it needs widths that stay ordered for every parameter value.
    bool is_surely_narrower = is_narrower && !from.width_expr && !e.width_expr;
    if (is_surely_narrower && is_plain_name) {
        std::string high = e.width_expr ? width + " - 1" : std::to_string(e.width - 1);
        return {std::format("{}({} downto 0)", names_.ref(from.text), high), found->second.kind,
                true};
    }
    rep kind = e.is_signed && !is_narrower ? rep::SGN : rep::UNS;
    rendered source = typed(convert(natural(from, kind), kind, from), from);
    return {std::format("resize({}, {})", source.text, width), kind, true};
}

// '(7 downto 0)', '(3)' or '(to_integer(i))': what follows the selected name.
std::string vhdl_writer::select_suffix(const expr &e)
{
    if (e.kind == expr_kind::INDEX) {
        return "(" + integer(*e.b) + ")";
    }
    std::string high = e.slice_hi_expr ? integer(*e.slice_hi_expr) : std::to_string(e.slice_hi);
    if (is_bit(e)) {
        return "(" + high + ")";
    }
    std::string low = e.slice_lo_expr ? integer(*e.slice_lo_expr) : std::to_string(e.slice_lo);
    return std::format("({} downto {})", high, low);
}

// A part-select whose base is a signal. Spelled out twice, as 'base + w - 1 downto base', it is
// often beyond GHDL's synthesis to pair the bounds, so reads and writes say the base once.
bool vhdl_writer::is_moving_slice(const expr &e)
{
    bool has_width = e.indexed_width != 0 || e.indexed_width_expr;
    return e.kind == expr_kind::SLICE && has_width && e.slice_lo_expr && e.slice_hi_expr &&
           (e.slice_lo_expr->width != 0 || e.slice_hi_expr->width != 0);
}

rendered vhdl_writer::selected(const expr &e)
{
    rendered base = natural(*e.a, natural_rep(*e.a));
    bool is_word = false;
    if (e.a->kind == expr_kind::NAME) {
        auto found = signals_.find(e.a->text);
        is_word = found != signals_.end() && found->second.is_memory;
    }
    // A bit of a vector is a std_logic; a word of a memory or a slice keeps the base's type.
    rep kind = !is_word && is_bit(e) ? rep::BIT : base.kind;
    if (is_moving_slice(e)) {
        std::string helper = use_helper(std::format("hb_part:{}", type_name(kind)));
        std::string width =
            e.indexed_width_expr ? integer(*e.indexed_width_expr) : std::to_string(e.indexed_width);
        return {std::format("{}({}, {}, {})", helper, base.text, integer(*e.slice_lo_expr), width),
                kind, true};
    }
    return {base.text + select_suffix(e), kind, true};
}

// A test for 'if' and 'when': a VHDL boolean.
std::string vhdl_writer::condition(const expr &e)
{
    if (is_comparison(e)) {
        return comparison(e, true).text;
    }
    if (e.kind == expr_kind::BIT_VECTOR_CONST) {
        return e.text.find('1') != std::string_view::npos ? "true" : "false";
    }
    if (is_logic_op(e) && is_bit(e)) {
        auto side = [&](const expr &part) {
            std::string text = condition(part);
            bool is_compound =
                (is_logic_op(part) && (part.bop != e.bop || e.bop == binary_op::LOGICAL_XNOR)) ||
                (part.kind == expr_kind::UNARY && part.uop == unary_op::LOGICAL_NOT);
            return is_compound ? "(" + text + ")" : text;
        };
        return std::format("{} {} {}", side(*e.a), operator_text(e.bop), side(*e.b));
    }
    if (e.kind == expr_kind::UNARY && e.uop == unary_op::LOGICAL_NOT && is_bit(e)) {
        if (e.a->kind == expr_kind::NAME || e.a->kind == expr_kind::SLICE ||
            e.a->kind == expr_kind::INDEX) {
            return value(*e.a, rep::BIT) + " = '0'";
        }
        return "not (" + condition(*e.a) + ")";
    }
    if (e.kind == expr_kind::UNARY && e.uop == unary_op::REDUCE_OR && !style_.vhdl93) {
        rep kind = natural_rep(*e.a);
        rendered operand = typed(convert(natural(*e.a, kind), kind, *e.a), *e.a);
        if (kind == rep::UNS || kind == rep::SGN) {
            return operand.operand() + " /= 0";
        }
        return std::format("(or {}) = '1'", operand.operand());
    }
    return value(e, rep::BIT) + " = '1'";
}

// A VHDL integer: parameter arithmetic, or a signal used as an index.
std::string vhdl_writer::integer(const expr &e)
{
    if (e.width != 0) {
        auto found = e.kind == expr_kind::NAME ? signals_.find(e.text) : signals_.end();
        if (found != signals_.end() && found->second.is_integer) {
            return names_.ref(e.text);
        }
        std::string bits = value(e, e.is_signed ? rep::SGN : rep::UNS);
        return std::format("to_integer({})", bits);
    }
    if (e.kind == expr_kind::INT_CONST) {
        return std::string(e.text);
    }
    if (e.kind == expr_kind::BIT_VECTOR_CONST) { // elaboration says if it doesn't fit
        return std::format("to_integer(unsigned'(\"{}\"))", e.text);
    }
    if (e.kind == expr_kind::NAME) {
        auto found = signals_.find(e.text);
        if (found != signals_.end() && !found->second.is_integer) {
            std::string name = names_.ref(e.text);
            return found->second.kind == rep::BIT
                       ? std::format("to_integer(unsigned'(0 => {}))", name)
                       : std::format("to_integer(unsigned({}))", name);
        }
        return names_.ref(e.text);
    }
    if (e.kind == expr_kind::CALL) {
        std::string_view helper = e.text == "$clog2" ? "hb_clog2" : "hb_at_least_one";
        return std::format("{}({})", use_helper(helper), integer(*e.args[0]));
    }
    if (e.kind == expr_kind::COND) {
        return std::format("{}({}, {}, {})", use_helper("hb_if:integer"), integer_test(*e.a),
                           integer(*e.b), integer(*e.c));
    }
    if (e.kind == expr_kind::UNARY && e.uop == unary_op::NEGATE) {
        return "-(" + integer(*e.a) + ")";
    }
    bool is_bit_operator = is_logic_op(e) && !is_truth(e);
    if (is_bit_operator || e.bop == binary_op::SHL || e.bop == binary_op::SHR_ZERO) {
        std::string_view helper = "hb_int_shr";
        if (e.bop == binary_op::SHL) {
            helper = "hb_int_shl";
        } else if (e.bop == binary_op::LOGICAL_AND) {
            helper = "hb_int_and";
        } else if (e.bop == binary_op::LOGICAL_OR) {
            helper = "hb_int_or";
        } else if (e.bop == binary_op::LOGICAL_XOR) {
            helper = "hb_int_xor";
        }
        return std::format("{}({}, {})", use_helper(helper), integer(*e.a), integer(*e.b));
    }
    bool is_test = e.kind == expr_kind::UNARY || is_comparison(e) || is_logic_op(e);
    if (is_test) {
        return std::format("{}({}, 1, 0)", use_helper("hb_if:integer"), integer_test(e));
    }
    auto side = [&](const expr &part) {
        std::string text = integer(part);
        bool is_compound = part.kind == expr_kind::BINARY && part.width == 0;
        return is_compound || text.starts_with('-') ? "(" + text + ")" : text;
    };
    return std::format("{} {} {}", side(*e.a), operator_text(e.bop), side(*e.b));
}

// Whether an integer tree stands for a condition or a bit vector, and not for a number.
bool vhdl_writer::is_flag(const expr &e) const
{
    auto found = e.kind == expr_kind::NAME ? signals_.find(e.text) : signals_.end();
    bool is_bits = found != signals_.end() && !found->second.is_integer;
    return e.width != 0 || is_bits || is_truth(e);
}

// Parameters of one bit stay out of 'to_integer': GHDL wants a generate's condition static.
std::string vhdl_writer::integer_test(const expr &e)
{
    if (e.width != 0) {
        return condition(e);
    }
    auto found = e.kind == expr_kind::NAME ? signals_.find(e.text) : signals_.end();
    if (found != signals_.end() && !found->second.is_integer) {
        std::string name = names_.ref(e.text);
        return found->second.kind == rep::BIT ? name + " = '1'"
                                              : std::format("unsigned({}) /= 0", name);
    }
    bool is_against_zero = is_comparison(e) && e.b->kind == expr_kind::INT_CONST &&
                           e.b->text == "0" && e.b->width == 0 && is_flag(*e.a);
    if (is_against_zero && e.bop == binary_op::NEQ) {
        return integer_test(*e.a);
    }
    if (is_against_zero && e.bop == binary_op::EQ) {
        return "not (" + integer_test(*e.a) + ")";
    }
    if (is_comparison(e)) {
        return std::format("{} {} {}", integer(*e.a), operator_text(e.bop), integer(*e.b));
    }
    if (is_logic_op(e) && is_truth(e)) {
        return std::format("({}) {} ({})", integer_test(*e.a), operator_text(e.bop),
                           integer_test(*e.b));
    }
    if (e.kind == expr_kind::UNARY && e.uop == unary_op::LOGICAL_NOT) {
        return "not (" + integer_test(*e.a) + ")";
    }
    return integer(e) + " /= 0";
}

} // namespace hb::emit
