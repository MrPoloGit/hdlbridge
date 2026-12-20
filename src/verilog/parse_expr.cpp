// parse_expr.cpp - expressions and numbers.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/parser.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <string>

namespace hb::verilog
{

namespace
{

constexpr int max_nesting = 200;
constexpr int max_number_width = 65536;

struct operator_level {
    std::string_view text;
    int precedence;
};

constexpr std::array<operator_level, 25> binary_operators = {{
    {"**", 11}, {"*", 10},  {"/", 10},  {"%", 10},  {"+", 9},  {"-", 9}, {"<<", 8},
    {">>", 8},  {"<<<", 8}, {">>>", 8}, {"<", 7},   {"<=", 7}, {">", 7}, {">=", 7},
    {"==", 6},  {"!=", 6},  {"===", 6}, {"!==", 6}, {"&", 5},  {"^", 4}, {"^~", 4},
    {"~^", 4},  {"|", 3},   {"&&", 2},  {"||", 1},
}};

constexpr std::array<std::string_view, 10> unary_operators = {"+", "-", "!",  "~",  "&",
                                                              "|", "^", "~&", "~|", "~^"};

// A string's characters, with its escapes ('\n', '\"', '\101') worked out.
std::string unescaped(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            out += text[i];
            continue;
        }
        char c = text[++i];
        if (c >= '0' && c <= '7') {
            unsigned value = 0;
            for (int n = 0; n < 3 && i < text.size() && text[i] >= '0' && text[i] <= '7'; ++n) {
                value = value * 8 + static_cast<unsigned>(text[i++] - '0');
            }
            --i;
            out += static_cast<char>(value & 0xffU);
        } else {
            char escaped = c;
            if (c == 'n') {
                escaped = '\n';
            } else if (c == 't') {
                escaped = '\t';
            }
            out += escaped;
        }
    }
    return out;
}

// The bits of a decimal number, MSB first, with no leading zeros.
std::string decimal_bits(std::string_view digits)
{
    std::string reversed; // LSB first
    for (char d : digits) {
        auto carry = static_cast<unsigned>(d - '0');
        for (char &bit : reversed) {
            unsigned sum = static_cast<unsigned>(bit - '0') * 10U + carry;
            bit = static_cast<char>('0' + (sum & 1U));
            carry = sum >> 1U;
        }
        for (; carry != 0; carry >>= 1U) {
            reversed += static_cast<char>('0' + (carry & 1U));
        }
    }
    std::reverse(reversed.begin(), reversed.end());
    return reversed.empty() ? "0" : reversed;
}

// The bits of a binary, octal or hexadecimal number; "" if a digit doesn't fit the base.
std::string based_bits(std::string_view digits, unsigned digit_width)
{
    std::string bits;
    for (char c : digits) {
        if (c == 'x' || c == 'X' || c == 'z' || c == 'Z' || c == '?') {
            bits.append(digit_width, c == 'x' || c == 'X' ? 'x' : 'z');
            continue;
        }
        char lower = static_cast<char>(c | 0x20);
        unsigned value = c >= '0' && c <= '9' ? static_cast<unsigned>(c - '0')
                                              : static_cast<unsigned>(lower - 'a') + 10U;
        if (value >= (1U << digit_width)) {
            return {};
        }
        for (unsigned i = digit_width; i-- > 0;) {
            bits += ((value >> i) & 1U) != 0 ? '1' : '0';
        }
    }
    return bits;
}

// Cuts or extends `bits` to `width`; x and z extend with themselves.
std::string fit(const std::string &bits, std::size_t width)
{
    if (bits.size() >= width) {
        return bits.substr(bits.size() - width);
    }
    char fill = bits.front() == 'x' || bits.front() == 'z' ? bits.front() : '0';
    return std::string(width - bits.size(), fill) + bits;
}

} // namespace

expr *parser::make(expr_kind kind, location loc, std::string_view text, expr *a, expr *b, expr *c)
{
    auto *e = arena_.make<expr>();
    e->kind = kind;
    e->loc = loc;
    e->text = text;
    e->a = a;
    e->b = b;
    e->c = c;
    return e;
}

expr *parser::parse_expression()
{
    location loc = here();
    if (depth_ >= max_nesting) {
        error("this expression is nested too deeply");
        skip_statement();
        return make(expr_kind::NAME, loc);
    }
    ++depth_;
    expr *e = parse_binary(1);
    if (accept("?")) {
        expr *when_true = parse_expression();
        expect(":");
        e = make(expr_kind::TERNARY, loc, "?", e, when_true, parse_expression());
    }
    --depth_;
    return e;
}

// Precedence climbing; all of Verilog's binary operators associate to the left.
expr *parser::parse_binary(int min_precedence)
{
    expr *left = parse_unary();
    constexpr int relational = 7;
    while (peek().kind == token_kind::PUNCT || (is_sv() && at("inside"))) {
        if (at("inside")) {
            if (min_precedence > relational) {
                break;
            }
            left = parse_inside(left);
            continue;
        }
        // NOLINTNEXTLINE(*-qualified-auto): a class in MSVC, a pointer elsewhere
        const auto found =
            std::find_if(binary_operators.begin(), binary_operators.end(),
                         [&](const operator_level &o) { return o.text == peek().text; });
        if (found == binary_operators.end() || found->precedence < min_precedence) {
            break;
        }
        location loc = here();
        std::string_view op = next().text;
        left = make(expr_kind::BINARY, loc, op, left, parse_binary(found->precedence + 1));
    }
    return left;
}

expr *parser::parse_unary()
{
    location loc = here();
    bool is_unary = peek().kind == token_kind::PUNCT &&
                    std::find(unary_operators.begin(), unary_operators.end(), peek().text) !=
                        unary_operators.end();
    if (!is_unary) {
        return parse_operand();
    }
    std::string_view op = next().text;
    if (++depth_ > max_nesting) {
        error("this expression is nested too deeply");
        skip_statement();
        --depth_;
        return make(expr_kind::NAME, loc);
    }
    expr *e = make(expr_kind::UNARY, loc, op, parse_unary());
    --depth_;
    return e;
}

// A primary, and any SystemVerilog casts of it: 'int'(x)', '8'(x)', '(W+1)'(x)'.
expr *parser::parse_operand()
{
    expr *e = parse_primary();
    while (is_sv() && at("'") && at("(", 1)) {
        location loc = here();
        next();
        next();
        expr *value = parse_expression();
        expect(")");
        e = make(expr_kind::CAST, loc, {}, e, value);
    }
    return e;
}

// A string is also a number, 8 bits a character; 'text' keeps it as written.
expr *parser::parse_string()
{
    location loc = here();
    expr *e = make(expr_kind::STRING, loc, next().text);
    std::string bits;
    for (char letter : unescaped(e->text)) {
        auto c = static_cast<unsigned char>(letter);
        for (int i = 7; i >= 0; --i) {
            bits += ((c >> i) & 1) != 0 ? '1' : '0';
        }
    }
    bits = bits.empty() ? "00000000" : bits;
    char *copy = arena_.allocate_bytes(bits.size(), 1);
    std::copy(bits.begin(), bits.end(), copy);
    e->bits = {copy, bits.size()};
    e->is_sized = true;
    return e;
}

expr *parser::parse_primary()
{
    location loc = here();
    const token &t = peek();
    if (t.kind == token_kind::NUMBER || t.kind == token_kind::BASED_NUMBER) {
        return parse_number();
    }
    if (t.kind == token_kind::STRING) {
        return parse_string();
    }
    if (t.kind == token_kind::IDENTIFIER) {
        return parse_name();
    }
    if (t.kind == token_kind::SYSTEM_NAME) {
        expr *call = make(expr_kind::SYSTEM_CALL, loc, next().text);
        std::vector<expr *> args;
        if (accept("(")) {
            for (bool again = true; again; again = accept(",")) {
                args.push_back(parse_expression());
            }
            expect(")");
        }
        call->args = hb::common::make_array<expr *>(arena_, args);
        return call;
    }
    if (accept("(")) {
        expr *inner = parse_expression();
        expect(")");
        return inner;
    }
    if (is_sv() && at("'") && at("{", 1)) {
        return parse_pattern();
    }
    if (at("{")) {
        return parse_concatenation();
    }
    error(std::format("expected an expression before '{}'", t.text));
    if (!at(";") && !at(")") && !at("end") && !at("endmodule")) {
        next();
    }
    return make(expr_kind::NAME, loc);
}

// A name with its selects, or a function call.
expr *parser::parse_name()
{
    location loc = here();
    std::string_view name = next().text;
    std::string_view package;
    if (is_sv() && accept("::")) {
        package = name;
        name = expect_name();
    }
    if (!is_sv() && at(".")) {
        error("hierarchical names aren't supported");
        while (accept(".")) {
            expect_name();
        }
    }
    if (accept("(")) {
        expr *call = make(expr_kind::CALL, loc, name);
        call->package = package;
        std::vector<expr *> args;
        std::vector<expr *> keys; // SV's '.name(value)' arguments
        while (!at(")") && peek().kind != token_kind::END) {
            if (is_sv() && accept(".")) {
                keys.push_back(make(expr_kind::NAME, here(), expect_name()));
                expect("(");
                args.push_back(parse_expression());
                expect(")");
            } else {
                args.push_back(parse_expression());
            }
            if (!accept(",")) {
                break;
            }
        }
        expect(")");
        if (!keys.empty() && keys.size() != args.size()) {
            error("arguments by name and by position can't be mixed");
            keys.clear();
        }
        call->args = hb::common::make_array<expr *>(arena_, args);
        call->keys = hb::common::make_array<expr *>(arena_, keys);
        return call;
    }
    expr *e = make(expr_kind::NAME, loc, name);
    e->package = package;
    while (at("[") || (is_sv() && at("."))) {
        location select = here();
        if (accept(".")) {
            std::string_view member =
                peek().kind == token_kind::IDENTIFIER ? next().text : expect_name();
            e = make(expr_kind::MEMBER, select, member, e);
            continue;
        }
        next();
        expr *first = parse_expression();
        if (accept(":")) {
            e = make(expr_kind::PART_SELECT, select, {}, e, first, parse_expression());
        } else if (accept("+:")) {
            e = make(expr_kind::UP_SELECT, select, {}, e, first, parse_expression());
        } else if (accept("-:")) {
            e = make(expr_kind::DOWN_SELECT, select, {}, e, first, parse_expression());
        } else {
            e = make(expr_kind::BIT_SELECT, select, {}, e, first);
        }
        expect("]");
    }
    return e;
}

expr *parser::parse_concatenation()
{
    location loc = here();
    next();
    if (is_sv() && (at("<<") || at(">>"))) { // streaming: '{<<8{x}}'
        std::string_view direction = next().text;
        expr *size = at("{") ? nullptr : parse_expression();
        std::vector<expr *> parts;
        if (expect("{")) {
            for (bool again = true; again; again = accept(",")) {
                parts.push_back(parse_expression());
            }
            expect("}");
        }
        expect("}");
        expr *stream = make(expr_kind::STREAM, loc, direction, size);
        stream->args = hb::common::make_array<expr *>(arena_, parts);
        return stream;
    }
    std::vector<expr *> parts = {parse_expression()};
    expr *result = nullptr;
    if (at("{")) { // {count{a, b}}
        next();
        std::vector<expr *> repeated;
        for (bool again = true; again; again = accept(",")) {
            repeated.push_back(parse_expression());
        }
        expect("}");
        result = make(expr_kind::REPLICATE, loc, {}, parts.front());
        result->args = hb::common::make_array<expr *>(arena_, repeated);
    } else {
        while (accept(",")) {
            parts.push_back(parse_expression());
        }
        result = make(expr_kind::CONCAT, loc);
        result->args = hb::common::make_array<expr *>(arena_, parts);
    }
    expect("}");
    return result;
}

// 12, 'h1F, 8'sb1010: a size is a separate token from the based part.
expr *parser::parse_number()
{
    expr *e = make(expr_kind::NUMBER, here());
    if (peek().kind == token_kind::BASED_NUMBER && peek().is_sv && peek().text.size() == 2 &&
        std::string_view("01xXzZ").find(peek().text[1]) != std::string_view::npos) {
        std::string_view text = next().text;
        e->kind = expr_kind::FILL;
        e->text = text;
        char bit = static_cast<char>(text[1] | 0x20);
        e->bits = text.substr(1);
        if (bit == 'x' || bit == 'z') {
            e->bits = bit == 'x' ? "x" : "z";
        }
        return e;
    }
    std::string size;
    if (peek().kind == token_kind::NUMBER) {
        size = next().text;
        std::erase(size, '_');
        if (peek().kind != token_kind::BASED_NUMBER) {
            std::string bits = "0" + decimal_bits(size); // signed, so keep a zero sign bit
            bits = fit(bits, std::max<std::size_t>(bits.size(), 32));
            char *copy = arena_.allocate_bytes(bits.size(), 1);
            std::copy(bits.begin(), bits.end(), copy);
            e->bits = {copy, bits.size()};
            e->is_signed = true;
            e->is_written_unsized = true;
            return e;
        }
    }
    e->is_written_unsized = size.empty();
    std::string_view text = next().text; // "'sb1010"
    std::size_t i = 1;
    e->is_signed = text.size() > i && (text[i] == 's' || text[i] == 'S');
    i += e->is_signed ? 1 : 0;
    char base = static_cast<char>(text[i] | 0x20);
    std::string digits(text.substr(i + 1));
    std::erase_if(digits, [](char c) { return c == '_' || c == ' ' || c == '\t'; });
    std::string bits;
    if (base == 'd' && digits.find_first_not_of("0123456789") == std::string::npos) {
        bits = digits.empty() ? std::string{} : decimal_bits(digits);
    } else if (base == 'b') {
        bits = based_bits(digits, 1);
    } else if (base == 'o') {
        bits = based_bits(digits, 3);
    } else if (base == 'h') {
        bits = based_bits(digits, 4);
    } else if (digits == "x" || digits == "X") {
        bits = "x";
    } else if (digits == "z" || digits == "?") {
        bits = "z";
    }
    if (bits.empty()) {
        error("this number has no digits, or digits that don't fit its base");
        bits = "0";
    }
    std::size_t width = std::max<std::size_t>(bits.size(), 32);
    if (!size.empty()) {
        e->is_sized = true;
        width = size.size() > 6 ? 0 : static_cast<std::size_t>(std::stoul(size));
        if (width == 0 || width > max_number_width) {
            error("a number's size must be between 1 and 65536");
            width = 1;
        }
    }
    bits = fit(bits, width);
    char *copy = arena_.allocate_bytes(bits.size(), 1);
    std::copy(bits.begin(), bits.end(), copy);
    e->bits = {copy, bits.size()};
    return e;
}

// A target: a name with selects, or a concatenation of targets.
expr *parser::parse_lvalue()
{
    if (at("{")) {
        return parse_concatenation();
    }
    if (peek().kind == token_kind::IDENTIFIER) {
        return parse_name();
    }
    location loc = here();
    error(std::format("expected a signal to assign to before '{}'", peek().text));
    return make(expr_kind::NAME, loc);
}

} // namespace hb::verilog
