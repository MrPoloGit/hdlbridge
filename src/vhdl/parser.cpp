// parser.cpp - recursive-descent parser for entities, architectures,
// ports, signals, concurrent/sequential statements and expressions.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/parser.hpp"

#include <cctype>
#include <charconv>
#include <cstring>
#include <format>

namespace hb::vhdl
{

namespace
{

bool case_insensitive_equal(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

int parse_decimal_literal_value(std::string_view spelling)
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

} // namespace

parser::parser(lexer &lex, hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
               std::string file_name)
    : lexer_(lex), arena_(arena), diagnostics_(diagnostics), file_name_(std::move(file_name))
{
    current_ = lexer_.next();
}

token parser::advance()
{
    token result = current_;
    current_ = lexer_.next();
    return result;
}

bool parser::check(token_kind kind) const { return current_.kind == kind; }

bool parser::accept(token_kind kind)
{
    if (!check(kind)) {
        return false;
    }
    advance();
    return true;
}

std::string_view parser::describe(const token &t)
{
    return t.spelling.empty() ? token_kind_name(t.kind) : t.spelling;
}

token parser::combine_span(token first, token last)
{
    const char *begin = first.spelling.data();
    const char *end = last.spelling.data() + last.spelling.size();
    first.spelling = std::string_view(begin, static_cast<std::size_t>(end - begin));
    return first;
}

token parser::expect(token_kind kind, std::string_view what)
{
    if (check(kind)) {
        return advance();
    }
    diagnostics_.report(hb::common::severity::error, {file_name_, current_.line, current_.column},
                        std::format("expected {} but found {}", what, describe(current_)));
    token err = current_;
    err.kind = token_kind::error;
    return err;
}

// Recovers from a malformed declaration or statement by scanning to the
// next ';' (consumed) or a structural keyword (left for the caller).
// Always advances at least once when not already at end of file, even
// if current_ is already one of those structural keywords: a caller
// whose own loop guard doesn't exclude that keyword would otherwise spin
// forever re-reporting the same diagnostic without making progress (this
// happened once already; see the architecture-declarative-part test).
void parser::recover_to_semicolon()
{
    if (check(token_kind::end_of_file)) {
        return;
    }
    advance();
    while (!check(token_kind::semicolon) && !check(token_kind::kw_begin) &&
           !check(token_kind::kw_end) && !check(token_kind::kw_elsif) &&
           !check(token_kind::kw_else) && !check(token_kind::end_of_file)) {
        advance();
    }
    accept(token_kind::semicolon);
}

void parser::check_optional_end_label(std::string_view expected_name)
{
    if (!check(token_kind::identifier)) {
        return;
    }
    token label = advance();
    if (!case_insensitive_equal(label.spelling, expected_name)) {
        diagnostics_.report(hb::common::severity::error, {file_name_, label.line, label.column},
                            std::format("end label '{}' does not match declaration name '{}'",
                                        label.spelling, expected_name));
    }
}

std::vector<token> parser::parse_identifier_list()
{
    std::vector<token> names;
    token first = expect(token_kind::identifier, "an identifier");
    if (first.kind == token_kind::identifier) {
        names.push_back(first);
    }
    while (accept(token_kind::comma)) {
        token next = expect(token_kind::identifier, "an identifier");
        if (next.kind == token_kind::identifier) {
            names.push_back(next);
        }
    }
    return names;
}

// A range bound: either a plain decimal literal, or a package-constant
// name with an optional "+ N"/"- N" offset (e.g. "WIDTH - 1"). Returns
// false (consuming nothing further) if the next tokens don't match
// either shape, so the caller can fall back to raw-text skipping for
// anything more general (a full expression bound needs generics, M4).
bool parser::parse_range_bound(int &value, std::string_view &name, int &name_line, int &name_column,
                               token &last)
{
    if (check(token_kind::decimal_literal)) {
        token lit = advance();
        last = lit;
        value = parse_decimal_literal_value(lit.spelling);
        name = {};
        return true;
    }
    if (check(token_kind::identifier)) {
        token ident = advance();
        last = ident;
        name = ident.spelling;
        name_line = ident.line;
        name_column = ident.column;
        value = 0;
        if (check(token_kind::plus) || check(token_kind::minus)) {
            bool negative = check(token_kind::minus);
            advance();
            if (!check(token_kind::decimal_literal)) {
                return false;
            }
            token offset = advance();
            last = offset;
            value = parse_decimal_literal_value(offset.spelling);
            if (negative) {
                value = -value;
            }
        }
        return true;
    }
    return false;
}

// Like parse_range_bound, but also recognizing '<name>'length [+N|-N]'
// (VHDL's own width-of-an-unconstrained-parameter idiom, e.g. 'd'length
// -1'): `attribute_base` is non-empty exactly then, with `name` left
// empty (resolved only once lowering knows '<name>''s own real width,
// see lower.cpp's lower_function_specialization). parse_range_bound's
// own identifier branch already stops exactly before the apostrophe
// here (it only ever looks for a '+'/'-' offset next), so there is
// nothing to rewind either way.
bool parser::parse_range_bound_with_length(int &value, std::string_view &name,
                                           std::string_view &attribute_base, int &name_line,
                                           int &name_column, token &last)
{
    attribute_base = {};
    if (!parse_range_bound(value, name, name_line, name_column, last)) {
        return false;
    }
    if (!name.empty() && check(token_kind::apostrophe)) {
        advance();
        token attr = expect(token_kind::identifier, "an attribute name");
        if (!case_insensitive_equal(attr.spelling, "length")) {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, attr.line, attr.column},
                std::format("'{}' is not supported in a range bound (only 'length' is)",
                            attr.spelling));
        }
        attribute_base = name;
        name = {};
        last = attr;
        if (check(token_kind::plus) || check(token_kind::minus)) {
            bool negative = check(token_kind::minus);
            advance();
            if (check(token_kind::decimal_literal)) {
                token offset = advance();
                last = offset;
                value = parse_decimal_literal_value(offset.spelling);
                if (negative) {
                    value = -value;
                }
            }
        }
    }
    return true;
}

// Consumes a parenthesized constraint. When it is exactly the common
// "(<bound> downto|to <bound>)" shape (see parse_range_bound), also
// fills in `out`'s constant-range fields; anything else (a generic or
// general expression bound) only yields the raw text, and needs
// constant evaluation that arrives with generics later in M4.
std::string_view parser::parse_optional_constraint_text(subtype_indication &out)
{
    if (!check(token_kind::left_paren)) {
        return {};
    }
    token open = advance();
    token last = open;

    if (check(token_kind::decimal_literal) || check(token_kind::identifier)) {
        // No rewind on a mismatch below: whatever this probe already
        // consumed is still exactly one open paren deep (identifiers,
        // literals and a sign have no parens of their own), so falling
        // through to the depth-counting skip loop from here still finds
        // the real matching ')' -- it only needs to track parens, not
        // replay tokens.
        int high_value = 0;
        std::string_view high_name;
        int high_name_line = 0;
        int high_name_column = 0;
        token high_last = open;
        std::string_view high_attribute_base;
        bool got_high = parse_range_bound_with_length(high_value, high_name, high_attribute_base,
                                                      high_name_line, high_name_column, high_last);
        if (got_high && (check(token_kind::kw_downto) || check(token_kind::kw_to))) {
            bool ascending = check(token_kind::kw_to);
            advance();
            int low_value = 0;
            std::string_view low_name;
            int low_name_line = 0;
            int low_name_column = 0;
            token low_last = high_last;
            bool got_low =
                parse_range_bound(low_value, low_name, low_name_line, low_name_column, low_last);
            if (got_low && check(token_kind::right_paren)) {
                last = advance();
                out.has_constant_range = true;
                out.ascending = ascending;
                out.first_bound = high_value;
                out.first_bound_name = high_name;
                out.first_bound_line = high_name_line;
                out.first_bound_column = high_name_column;
                out.first_bound_attribute_base = high_attribute_base;
                out.second_bound = low_value;
                out.second_bound_name = low_name;
                out.second_bound_line = low_name_line;
                out.second_bound_column = low_name_column;
                return combine_span(open, last).spelling;
            }
            // 'string(1 to <name>'length [+|-|*|/ N])': parse_range_bound
            // just above already consumed a bare identifier (`got_low`,
            // with `low_name` set) before finding it wasn't immediately
            // followed by ')' -- safe to keep consuming forward from
            // exactly here (never a rewind), since an identifier has no
            // parens of its own to have swallowed. Not folded into
            // parse_range_bound_with_length itself: that function's own
            // '+N|-N' convention means a plain signed offset added after
            // resolving the attribute, which doesn't generalize to '*'/'/'
            // the same way, and no bound other than this one ever needs
            // either operator.
            if (got_low && !low_name.empty() && check(token_kind::apostrophe)) {
                advance();
                token attr = expect(token_kind::identifier, "an attribute name");
                if (!case_insensitive_equal(attr.spelling, "length")) {
                    diagnostics_.report(
                        hb::common::severity::error, {file_name_, attr.line, attr.column},
                        std::format("'{}' is not supported in a 'string' bound (only 'length' is)",
                                    attr.spelling));
                }
                char op = '\0';
                int operand = 0;
                if (check(token_kind::plus) || check(token_kind::minus) ||
                    check(token_kind::star) || check(token_kind::slash)) {
                    op = current_.spelling.empty() ? '\0' : current_.spelling[0];
                    advance();
                    if (check(token_kind::decimal_literal)) {
                        token lit = advance();
                        operand = parse_decimal_literal_value(lit.spelling);
                    }
                }
                if (check(token_kind::right_paren)) {
                    last = advance();
                    out.ascending = ascending;
                    out.first_bound = high_value;
                    out.first_bound_name = high_name;
                    out.first_bound_line = high_name_line;
                    out.first_bound_column = high_name_column;
                    out.first_bound_attribute_base = high_attribute_base;
                    out.string_length_base = low_name;
                    out.string_length_op = op;
                    out.string_length_operand = operand;
                    return combine_span(open, last).spelling;
                }
                // Malformed tail: fall through to raw-text skipping below,
                // continuing from wherever this attempt stopped.
            }
        }
        // Not the simple shape after all: fall through to raw-text
        // skipping below, continuing from wherever the probe stopped.
    }

    int depth = 1;
    while (depth > 0 && !check(token_kind::end_of_file)) {
        if (check(token_kind::left_paren)) {
            ++depth;
        } else if (check(token_kind::right_paren)) {
            --depth;
        }
        last = advance();
    }
    if (depth > 0) {
        diagnostics_.report(hb::common::severity::error, {file_name_, open.line, open.column},
                            "unterminated subtype constraint");
    }
    return combine_span(open, last).spelling;
}

// A scalar type's own unparenthesized 'range <low> to|downto <high>'
// constraint (e.g. 'natural range 0 to 2'), never enforced -- just
// skipped, the same "no range check attempted" stance integer/natural/
// positive already take with no constraint at all. EOF is checked
// unconditionally every iteration, not gated behind `depth == 0`: the
// exact bug class `skip_default_expression` was once found to have.
void parser::parse_optional_scalar_range(subtype_indication &out)
{
    if (!check(token_kind::kw_range)) {
        return;
    }
    advance();
    out.has_scalar_range = true;
    int depth = 0;
    while (!check(token_kind::end_of_file)) {
        if (depth == 0 && (check(token_kind::semicolon) || check(token_kind::colon_eq) ||
                           check(token_kind::right_paren))) {
            return;
        }
        if (check(token_kind::left_paren)) {
            ++depth;
        } else if (check(token_kind::right_paren)) {
            --depth;
        }
        advance();
    }
}

subtype_indication parser::parse_subtype_indication()
{
    subtype_indication result;
    token name = expect(token_kind::identifier, "a type name");
    if (name.kind != token_kind::identifier) {
        return result;
    }
    result.name = name.spelling;
    result.line = name.line;
    result.column = name.column;
    result.constraint_text = parse_optional_constraint_text(result);
    parse_optional_scalar_range(result);
    return result;
}

port_mode parser::parse_optional_mode()
{
    if (accept(token_kind::kw_in)) {
        return port_mode::in_mode;
    }
    if (accept(token_kind::kw_out)) {
        return port_mode::out_mode;
    }
    if (accept(token_kind::kw_inout)) {
        return port_mode::inout_mode;
    }
    if (accept(token_kind::kw_buffer)) {
        return port_mode::buffer_mode;
    }
    if (accept(token_kind::kw_linkage)) {
        return port_mode::linkage_mode;
    }
    return port_mode::in_mode; // VHDL default when the mode is omitted
}

void parser::skip_default_expression()
{
    // Malformed input can close more parens than it opened, driving
    // `depth` negative; end_of_file must stop the loop regardless of
    // `depth`, or an unbalanced ')' before EOF loops forever (a real
    // libFuzzer-found hang, since EOF keeps re-matching every iteration).
    int depth = 0;
    while (!check(token_kind::end_of_file)) {
        if (depth == 0 && (check(token_kind::semicolon) || check(token_kind::right_paren))) {
            return;
        }
        if (check(token_kind::left_paren)) {
            ++depth;
        } else if (check(token_kind::right_paren)) {
            --depth;
        }
        advance();
    }
}

// A signal's own ':=' default, already past the ':='. Either a plain
// expression (a scalar/vector literal, the common non-array case, still
// not carried into the output -- see signal_decl's own doc comment), an
// '(others => <value>)' fill (parse_expression already special-cases
// this shape, so it's delegated there), or -- the one shape
// parse_expression doesn't have, needed for a memory's own element-by-
// element initial value (docs/CHECKLIST.md M4's "memory init") -- a
// parenthesized positional list, '(v0, v1, ..., vn)'. A single
// parenthesized value, '(v0)', is just that value (ordinary grouping,
// same as everywhere else in this grammar), not a one-element list.
expr *parser::parse_initial_value()
{
    if (!check(token_kind::left_paren)) {
        return parse_expression();
    }
    token open = advance(); // '('
    if (accept(token_kind::kw_others)) {
        expect(token_kind::arrow, "'=>'");
        expr *fill = parse_expression();
        expect(token_kind::right_paren, "')'");
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::others_fill;
        node->line = open.line;
        node->column = open.column;
        node->a = fill;
        return node;
    }
    // A record aggregate ('field => value, ...') looks exactly like a
    // positional list until '=>' does or doesn't follow one element
    // (parse_association_item uses this same trick for port/generic
    // maps): parse_expression() always stops right before '=>', since
    // it isn't a valid expression operator.
    std::vector<expr *> elements;
    std::vector<std::string_view> field_names;
    bool is_named = false;
    while (true) {
        expr *first = parse_expression();
        if (accept(token_kind::arrow)) {
            is_named = true;
            if (first->kind != expr_kind::name) {
                diagnostics_.report(hb::common::severity::error,
                                    {file_name_, first->line, first->column},
                                    "a record aggregate's field must be a plain name");
            }
            field_names.push_back(first->kind == expr_kind::name ? first->text
                                                                 : std::string_view{});
            elements.push_back(parse_expression());
        } else {
            if (is_named) {
                diagnostics_.report(hb::common::severity::error,
                                    {file_name_, first->line, first->column},
                                    "can't mix named and positional elements in one aggregate");
            }
            elements.push_back(first);
        }
        if (!accept(token_kind::comma)) {
            break;
        }
    }
    expect(token_kind::right_paren, "')'");
    if (!is_named && elements.size() == 1) {
        return elements[0];
    }
    expr *node = arena_.make<expr>();
    node->line = open.line;
    node->column = open.column;
    node->args = hb::common::make_array<expr *>(arena_, elements);
    if (is_named) {
        node->kind = expr_kind::record_aggregate;
        node->field_names = hb::common::make_array<std::string_view>(arena_, field_names);
    } else {
        node->kind = expr_kind::array_aggregate;
    }
    return node;
}

// 'name [, name...] : type [:= default] ; ...', the inside of an
// entity's 'generic ( ... );' clause. `type` goes through the same
// parse_subtype_indication() a constant's type does (see
// parse_constant_declaration), so a plain 'integer'/'natural'/'positive'
// parses with no extra code; lowering is what actually restricts the
// type to those three (docs/CHECKLIST.md M4 "generics").
void parser::parse_generic_clause(std::vector<generic_decl> &out)
{
    while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
        std::vector<token> names = parse_identifier_list();
        expect(token_kind::colon, "':'");
        subtype_indication type = parse_subtype_indication();
        expr *default_value = nullptr;
        if (accept(token_kind::colon_eq)) {
            default_value = parse_expression();
        }
        for (const token &name : names) {
            out.push_back(generic_decl{name.spelling, type, default_value, name.line, name.column});
        }
        if (!accept(token_kind::semicolon)) {
            break;
        }
    }
}

std::vector<port_decl> parser::parse_port_clause()
{
    std::vector<port_decl> ports;
    while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
        accept(token_kind::kw_signal); // optional and rarely written
        std::vector<token> names = parse_identifier_list();
        expect(token_kind::colon, "':'");
        port_mode mode = parse_optional_mode();
        subtype_indication type = parse_subtype_indication();
        accept(token_kind::kw_bus);
        if (accept(token_kind::colon_eq)) {
            skip_default_expression();
        }
        for (const token &name : names) {
            ports.push_back(port_decl{name.spelling, mode, type});
        }
        if (!accept(token_kind::semicolon)) {
            break;
        }
    }
    return ports;
}

// 'component' already confirmed (not yet consumed) by the caller's
// dispatch in parse_architecture: 'component <name> [is] [generic (
// ... );] [port ( ... );] end component [<name>];' -- reuses
// parse_generic_clause/parse_port_clause verbatim, since a component's
// own declarative shape is identical to an entity's (see
// component_decl).
component_decl parser::parse_component_declaration()
{
    expect(token_kind::kw_component, "'component'");
    token name = expect(token_kind::identifier, "a component name");
    accept(token_kind::kw_is);

    std::vector<generic_decl> generics;
    if (accept(token_kind::kw_generic)) {
        expect(token_kind::left_paren, "'('");
        parse_generic_clause(generics);
        expect(token_kind::right_paren, "')'");
        expect(token_kind::semicolon, "';'");
    }
    std::vector<port_decl> ports;
    if (accept(token_kind::kw_port)) {
        expect(token_kind::left_paren, "'('");
        ports = parse_port_clause();
        expect(token_kind::right_paren, "')'");
        expect(token_kind::semicolon, "';'");
    }

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_component);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    component_decl decl;
    decl.name = name.spelling;
    decl.generics = hb::common::make_array<generic_decl>(arena_, generics);
    decl.ports = hb::common::make_array<port_decl>(arena_, ports);
    decl.line = name.line;
    decl.column = name.column;
    return decl;
}

void parser::parse_signal_declaration(std::vector<signal_decl> &out)
{
    expect(token_kind::kw_signal, "'signal'");
    std::vector<token> names = parse_identifier_list();
    expect(token_kind::colon, "':'");
    subtype_indication type = parse_subtype_indication();
    accept(token_kind::kw_bus);
    expr *default_value = nullptr;
    if (accept(token_kind::colon_eq)) {
        default_value = parse_initial_value();
    }
    expect(token_kind::semicolon, "';'");
    for (const token &name : names) {
        out.push_back(signal_decl{name.spelling, type, default_value});
    }
}

// Only the enumeration-type form is supported: 'type <name> is
// (<literal>, <literal>, ...);'. Records, arrays and every other type
// declaration are separate, later M4 work (docs/CHECKLIST.md).
// 'type <name> is array (<bound> to|downto <bound>) of <element>;'
// already consumed through 'is'; parses the rest. See parse_range_bound
// for what a <bound> can be.
void parser::parse_array_type_declaration(token name, std::vector<type_decl> &out)
{
    advance(); // 'array'
    expect(token_kind::left_paren, "'('");

    int first_bound = 0;
    std::string_view first_name;
    int first_line = 0;
    int first_column = 0;
    token last = current_;
    bool got_first = parse_range_bound(first_bound, first_name, first_line, first_column, last);

    bool ascending = false;
    int second_bound = 0;
    std::string_view second_name;
    int second_line = 0;
    int second_column = 0;
    bool got_second = false;
    if (got_first && (check(token_kind::kw_downto) || check(token_kind::kw_to))) {
        ascending = check(token_kind::kw_to);
        advance();
        got_second = parse_range_bound(second_bound, second_name, second_line, second_column, last);
    }
    if (!got_first || !got_second) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected '<bound> to|downto <bound>' in an array type's range");
        recover_to_semicolon();
        return;
    }
    expect(token_kind::right_paren, "')'");
    expect(token_kind::kw_of, "'of'");
    subtype_indication element = parse_subtype_indication();
    expect(token_kind::semicolon, "';'");

    type_decl t;
    t.name = name.spelling;
    t.line = name.line;
    t.column = name.column;
    t.is_array = true;
    t.ascending = ascending;
    t.first_bound = first_bound;
    t.first_bound_name = first_name;
    t.first_bound_line = first_line;
    t.first_bound_column = first_column;
    t.second_bound = second_bound;
    t.second_bound_name = second_name;
    t.second_bound_line = second_line;
    t.second_bound_column = second_column;
    t.element_type = element;
    out.push_back(t);
}

// 'type <name> is record <name_list> : <type>; ... end record [<name>];'
// already consumed through 'is'; parses the rest. Only scalar/vector/
// enum fields are supported (no nested records or array fields yet).
void parser::parse_record_type_declaration(token name, std::vector<type_decl> &out)
{
    expect(token_kind::kw_record, "'record'");
    std::vector<record_field_decl> fields;
    while (!check(token_kind::kw_end) && !check(token_kind::end_of_file)) {
        std::vector<token> names = parse_identifier_list();
        expect(token_kind::colon, "':'");
        subtype_indication type = parse_subtype_indication();
        if (!accept(token_kind::semicolon)) {
            // Malformed field: recover_to_semicolon() is guaranteed to
            // consume at least one token (its own doc comment), unlike
            // expect(), which reports an error but leaves current_
            // untouched on a mismatch -- requiring it unconditionally
            // here, as every other call in this function does, risked
            // zero-progress looping forever on malformed input (found by
            // `make fuzz`: an out-of-memory hang from an ever-growing,
            // never-bounded diagnostics list, the same bug class M1's
            // "missing begin" fuzz finding was).
            diagnostics_.report(hb::common::severity::error,
                                {file_name_, current_.line, current_.column},
                                "expected ';' after a record field");
            recover_to_semicolon();
            continue;
        }
        for (const token &field_name : names) {
            fields.push_back(
                record_field_decl{field_name.spelling, type, field_name.line, field_name.column});
        }
    }
    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_record);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    type_decl t;
    t.name = name.spelling;
    t.line = name.line;
    t.column = name.column;
    t.is_record = true;
    t.fields = hb::common::make_array<record_field_decl>(arena_, fields);
    out.push_back(t);
}

void parser::parse_type_declaration(std::vector<type_decl> &out)
{
    expect(token_kind::kw_type, "'type'");
    token name = expect(token_kind::identifier, "a type name");
    expect(token_kind::kw_is, "'is'");

    if (check(token_kind::kw_array)) {
        parse_array_type_declaration(name, out);
        return;
    }
    if (check(token_kind::kw_record)) {
        parse_record_type_declaration(name, out);
        return;
    }

    expect(token_kind::left_paren, "'('");
    std::vector<enum_literal> literals;
    while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
        token lit = expect(token_kind::identifier, "an enumeration literal");
        if (lit.kind == token_kind::identifier) {
            literals.push_back(enum_literal{lit.spelling, lit.line, lit.column});
        }
        if (!accept(token_kind::comma)) {
            break;
        }
    }
    expect(token_kind::right_paren, "')'");
    expect(token_kind::semicolon, "';'");

    type_decl t;
    t.name = name.spelling;
    t.line = name.line;
    t.column = name.column;
    t.literals = hb::common::make_array<enum_literal>(arena_, literals);
    out.push_back(t);
}

void parser::parse_variable_declaration(std::vector<variable_decl> &out)
{
    expect(token_kind::kw_variable, "'variable'");
    std::vector<token> names = parse_identifier_list();
    expect(token_kind::colon, "':'");
    subtype_indication type = parse_subtype_indication();
    if (accept(token_kind::colon_eq)) {
        skip_default_expression();
    }
    expect(token_kind::semicolon, "';'");
    for (const token &name : names) {
        out.push_back(variable_decl{name.spelling, type});
    }
}

// 'shared' already confirmed (not yet consumed): 'shared variable <name>
// [, <name>...] : <type> [:= <default>];' (docs/CHECKLIST.md M4), in an
// architecture's declarative part. Same shape (and the same
// parse_initial_value handling, for a memory-shaped shared variable's
// own element-by-element initial value) as a plain signal's own
// declaration; see shared_variable_decl's own doc comment for why its
// *assignment* semantics need no extra parsing here at all.
void parser::parse_shared_variable_declaration(std::vector<shared_variable_decl> &out)
{
    expect(token_kind::kw_shared, "'shared'");
    expect(token_kind::kw_variable, "'variable'");
    std::vector<token> names = parse_identifier_list();
    expect(token_kind::colon, "':'");
    subtype_indication type = parse_subtype_indication();
    expr *default_value = nullptr;
    if (accept(token_kind::colon_eq)) {
        default_value = parse_initial_value();
    }
    expect(token_kind::semicolon, "';'");
    for (const token &name : names) {
        out.push_back(shared_variable_decl{name.spelling, type, default_value});
    }
}

// 'function' already confirmed (not yet consumed): 'function <name>
// (<params>) return <type> [is] <declarative part> begin <sequential
// statements> end [function] [<name>];' (docs/CHECKLIST.md M4's
// "subprograms"), in an architecture's declarative part -- see
// function_decl's own doc comment for what this deliberately doesn't
// cover (procedures, package-declared functions). Reuses
// parse_sequential_statements verbatim for the body, since a function's
// is the exact same grammar a process's own already is.
function_decl parser::parse_function_declaration()
{
    token fn_tok = expect(token_kind::kw_function, "'function'");
    token name = expect(token_kind::identifier, "a function name");

    std::vector<param_decl> params;
    if (accept(token_kind::left_paren)) {
        while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
            accept(token_kind::kw_constant); // optional, and the only mode a parameter can ever
                                             // have anyway -- both accepted but not otherwise
                                             // distinguished
            std::vector<token> names = parse_identifier_list();
            expect(token_kind::colon, "':'");
            accept(token_kind::kw_in);
            subtype_indication type = parse_subtype_indication();
            for (const token &n : names) {
                params.push_back(param_decl{n.spelling, type});
            }
            if (!accept(token_kind::semicolon)) {
                break;
            }
        }
        expect(token_kind::right_paren, "')'");
    }
    expect(token_kind::kw_return, "'return'");
    subtype_indication return_type = parse_subtype_indication();
    accept(token_kind::kw_is);

    std::vector<variable_decl> locals;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_variable)) {
            parse_variable_declaration(locals);
            continue;
        }
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            std::format("unsupported function declaration {} (only 'variable' is "
                                        "supported until later milestones)",
                                        describe(current_)));
        recover_to_semicolon();
    }
    expect(token_kind::kw_begin, "'begin'");
    std::vector<stmt *> body = parse_sequential_statements();
    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_function);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    function_decl fn;
    fn.name = name.spelling;
    fn.params = hb::common::make_array<param_decl>(arena_, params);
    fn.return_type = return_type;
    fn.locals = hb::common::make_array<variable_decl>(arena_, locals);
    fn.body = hb::common::make_array<stmt *>(arena_, body);
    fn.line = fn_tok.line;
    fn.column = fn_tok.column;
    return fn;
}

function_decl parser::parse_function_prototype()
{
    token fn_tok = expect(token_kind::kw_function, "'function'");
    token name = expect(token_kind::identifier, "a function name");

    std::vector<param_decl> params;
    if (accept(token_kind::left_paren)) {
        while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
            accept(token_kind::kw_constant);
            std::vector<token> names = parse_identifier_list();
            expect(token_kind::colon, "':'");
            accept(token_kind::kw_in);
            subtype_indication type = parse_subtype_indication();
            for (const token &n : names) {
                params.push_back(param_decl{n.spelling, type});
            }
            if (!accept(token_kind::semicolon)) {
                break;
            }
        }
        expect(token_kind::right_paren, "')'");
    }
    expect(token_kind::kw_return, "'return'");
    subtype_indication return_type = parse_subtype_indication();
    expect(token_kind::semicolon, "';'");

    function_decl fn;
    fn.name = name.spelling;
    fn.params = hb::common::make_array<param_decl>(arena_, params);
    fn.return_type = return_type;
    fn.line = fn_tok.line;
    fn.column = fn_tok.column;
    return fn;
}

// ---- Expressions -----------------------------------------------------
//
// expression      := logical
// logical         := relational ( ('and'|'or'|'xor'|'nand'|'nor'|'xnor') relational )*
// relational      := additive [ ('='|'/='|'<'|'<='|'>'|'>=') additive ]
// additive        := ['+'|'-'] multiplying ( ('+'|'-'|'&') multiplying )*
// multiplying     := unary ( ('*'|'/'|'mod'|'rem') unary )*
// unary           := 'not' unary | primary
// primary         := character_literal | '(' ('others' '=>' expression | expression) ')'
//                   | name ['(' args ')' | '\'' identifier]
//
// VHDL's shift/rotate operators ('sll', 'srl', 'sla', 'sra', 'rol',
// 'ror') and the 'abs'/'**' operators are not supported; numeric_std's
// shift_left/shift_right/rotate_left/rotate_right functions cover the
// common RTL case and are handled in lowering instead (docs/CHECKLIST.md
// M3).

expr *parser::parse_expression() { return parse_logical_expression(); }

expr *parser::parse_logical_expression()
{
    expr *left = parse_relational_expression();
    while (true) {
        binary_op op = binary_op::logical_and;
        if (check(token_kind::kw_and)) {
            op = binary_op::logical_and;
        } else if (check(token_kind::kw_or)) {
            op = binary_op::logical_or;
        } else if (check(token_kind::kw_xor)) {
            op = binary_op::logical_xor;
        } else if (check(token_kind::kw_nand)) {
            op = binary_op::logical_nand;
        } else if (check(token_kind::kw_nor)) {
            op = binary_op::logical_nor;
        } else if (check(token_kind::kw_xnor)) {
            op = binary_op::logical_xnor;
        } else {
            break;
        }
        advance();
        expr *right = parse_relational_expression();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::binary;
        node->line = left->line;
        node->column = left->column;
        node->bop = op;
        node->a = left;
        node->b = right;
        left = node;
    }
    return left;
}

expr *parser::parse_relational_expression()
{
    expr *left = parse_additive_expression();
    binary_op op = binary_op::eq;
    if (check(token_kind::equal)) {
        op = binary_op::eq;
    } else if (check(token_kind::not_equal)) {
        op = binary_op::neq;
    } else if (check(token_kind::less)) {
        op = binary_op::lt;
    } else if (check(token_kind::less_eq)) {
        op = binary_op::lte;
    } else if (check(token_kind::greater)) {
        op = binary_op::gt;
    } else if (check(token_kind::greater_eq)) {
        op = binary_op::gte;
    } else {
        return left;
    }
    advance();
    expr *right = parse_additive_expression();
    expr *node = arena_.make<expr>();
    node->kind = expr_kind::binary;
    node->line = left->line;
    node->column = left->column;
    node->bop = op;
    node->a = left;
    node->b = right;
    return node;
}

expr *parser::parse_additive_expression()
{
    expr *left;
    if (check(token_kind::minus)) {
        token minus_tok = advance();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::unary;
        node->line = minus_tok.line;
        node->column = minus_tok.column;
        node->uop = unary_op::negate;
        node->a = parse_multiplying_expression();
        left = node;
    } else {
        accept(token_kind::plus); // unary '+' is a no-op
        left = parse_multiplying_expression();
    }
    while (true) {
        binary_op op = binary_op::add;
        if (check(token_kind::plus)) {
            op = binary_op::add;
        } else if (check(token_kind::minus)) {
            op = binary_op::sub;
        } else if (check(token_kind::ampersand)) {
            op = binary_op::concat;
        } else {
            break;
        }
        advance();
        expr *right = parse_multiplying_expression();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::binary;
        node->line = left->line;
        node->column = left->column;
        node->bop = op;
        node->a = left;
        node->b = right;
        left = node;
    }
    return left;
}

expr *parser::parse_multiplying_expression()
{
    expr *left = parse_unary_expression();
    while (true) {
        binary_op op = binary_op::mul;
        if (check(token_kind::star)) {
            op = binary_op::mul;
        } else if (check(token_kind::slash)) {
            op = binary_op::div;
        } else if (check(token_kind::kw_mod)) {
            op = binary_op::mod;
        } else if (check(token_kind::kw_rem)) {
            op = binary_op::rem;
        } else {
            break;
        }
        advance();
        expr *right = parse_unary_expression();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::binary;
        node->line = left->line;
        node->column = left->column;
        node->bop = op;
        node->a = left;
        node->b = right;
        left = node;
    }
    return left;
}

expr *parser::parse_unary_expression()
{
    if (check(token_kind::kw_not)) {
        token not_tok = advance();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::unary;
        node->line = not_tok.line;
        node->column = not_tok.column;
        node->uop = unary_op::logical_not;
        node->a = parse_unary_expression();
        return node;
    }
    if (check(token_kind::kw_abs)) {
        // 'abs' is a keyword, not an identifier, so it never reaches
        // parse_name_or_call_or_attribute(); representing it as a call
        // node lets lowering handle 'abs x' and 'abs(x)' (the parens are
        // transparent, see parse_primary_expression) the same way.
        token abs_tok = advance();
        expr *operand = parse_unary_expression();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::call;
        node->line = abs_tok.line;
        node->column = abs_tok.column;
        node->callee = "abs";
        std::vector<expr *> args{operand};
        node->args = hb::common::make_array<expr *>(arena_, args);
        return node;
    }
    return parse_power_expression();
}

// '**' (exponentiation), VHDL's own highest-precedence binary operator,
// non-associative (the LRM allows no chained 'a**b**c' without parens,
// so unlike every other binary level here, this never loops).
expr *parser::parse_power_expression()
{
    expr *left = parse_primary_expression();
    if (!check(token_kind::double_star)) {
        return left;
    }
    advance();
    expr *right = parse_unary_expression(); // right-associative, allows a signed exponent
    expr *node = arena_.make<expr>();
    node->kind = expr_kind::binary;
    node->line = left->line;
    node->column = left->column;
    node->bop = binary_op::pow;
    node->a = left;
    node->b = right;
    return node;
}

expr *parser::parse_primary_expression()
{
    if (check(token_kind::character_literal)) {
        token lit = advance();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::bit_literal;
        node->line = lit.line;
        node->column = lit.column;
        node->text = lit.spelling;
        return node;
    }
    if (check(token_kind::decimal_literal)) {
        token lit = advance();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::int_literal;
        node->line = lit.line;
        node->column = lit.column;
        node->text = lit.spelling;
        return node;
    }
    if (check(token_kind::string_literal)) {
        token lit = advance();
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::vector_literal;
        node->line = lit.line;
        node->column = lit.column;
        node->text = lit.spelling;
        return node;
    }
    if (check(token_kind::bit_string_literal)) {
        token lit = advance();
        std::string_view decoded = decode_based_bit_string(lit);
        expr *node = arena_.make<expr>();
        node->line = lit.line;
        node->column = lit.column;
        if (decoded.empty()) {
            node->kind = expr_kind::bit_literal; // decode_based_bit_string already reported why
            return node;
        }
        node->kind = expr_kind::vector_literal;
        node->text = decoded;
        return node;
    }
    if (check(token_kind::left_paren)) {
        token open = advance();
        if (accept(token_kind::kw_others)) {
            expect(token_kind::arrow, "'=>'");
            expr *fill = parse_expression();
            expect(token_kind::right_paren, "')'");
            expr *node = arena_.make<expr>();
            node->kind = expr_kind::others_fill;
            node->line = open.line;
            node->column = open.column;
            node->a = fill;
            return node;
        }
        expr *inner = parse_expression();
        expect(token_kind::right_paren, "')'");
        return inner;
    }
    if (check(token_kind::identifier)) {
        return parse_name_or_call_or_attribute();
    }

    diagnostics_.report(hb::common::severity::error, {file_name_, current_.line, current_.column},
                        std::format("expected an expression but found {}", describe(current_)));
    int err_line = current_.line;
    int err_column = current_.column;
    if (!check(token_kind::end_of_file)) {
        advance(); // guarantee progress on malformed input
    }
    expr *node = arena_.make<expr>();
    node->kind = expr_kind::bit_literal;
    node->line = err_line;
    node->column = err_column;
    return node;
}

expr *parser::parse_name_or_call_or_attribute()
{
    token name = advance(); // an identifier; guaranteed by the caller's check()

    if (check(token_kind::left_paren)) {
        advance();
        if (!check(token_kind::right_paren)) {
            // Probe the first parenthesized expression before deciding
            // between a call/index ('name(a, b, ..)' or 'name(i)') and a
            // constant-bounded slice read ('name(hi downto lo)',
            // expr_kind::slice_read): told apart only by what follows it
            // ('downto'/'to' here, ','/')' otherwise) -- 'downto'/'to' are
            // dedicated keyword tokens, never part of an expression, so
            // parse_expression() always stops cleanly right before
            // either, nothing to rewind.
            expr *first = parse_expression();
            if (check(token_kind::kw_downto) || check(token_kind::kw_to)) {
                bool ascending = check(token_kind::kw_to);
                advance();
                expr *second = parse_expression();
                expect(token_kind::right_paren, "')'");
                auto *base = arena_.make<expr>();
                base->kind = expr_kind::name;
                base->line = name.line;
                base->column = name.column;
                base->text = name.spelling;
                expr *node = arena_.make<expr>();
                node->kind = expr_kind::slice_read;
                node->line = name.line;
                node->column = name.column;
                node->a = base;
                node->b = first;
                node->c = second;
                node->slice_ascending = ascending;
                return node;
            }
            std::vector<expr *> args{first};
            while (accept(token_kind::comma)) {
                args.push_back(parse_expression());
            }
            expect(token_kind::right_paren, "')'");
            expr *node = arena_.make<expr>();
            node->kind = expr_kind::call;
            node->line = name.line;
            node->column = name.column;
            node->callee = name.spelling;
            node->args = hb::common::make_array<expr *>(arena_, args);
            return node;
        }
        advance(); // ')': a zero-argument call, e.g. a parameterless function
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::call;
        node->line = name.line;
        node->column = name.column;
        node->callee = name.spelling;
        return node;
    }
    if (check(token_kind::apostrophe)) {
        advance();
        token attr = expect(token_kind::identifier, "an attribute name");
        expr *node = arena_.make<expr>();
        node->kind = expr_kind::attribute;
        node->line = name.line;
        node->column = name.column;
        node->text = name.spelling;
        node->callee = attr.spelling;
        return node;
    }
    if (check(token_kind::dot)) {
        advance();
        token field = expect(token_kind::identifier, "a field name");
        auto *base = arena_.make<expr>();
        base->kind = expr_kind::name;
        base->line = name.line;
        base->column = name.column;
        base->text = name.spelling;
        auto *node = arena_.make<expr>();
        node->kind = expr_kind::field;
        node->line = name.line;
        node->column = name.column;
        node->a = base;
        node->text = field.spelling;
        return node;
    }
    expr *node = arena_.make<expr>();
    node->kind = expr_kind::name;
    node->line = name.line;
    node->column = name.column;
    node->text = name.spelling;
    return node;
}

// ---- Statements --------------------------------------------------------

// A signal ('<=') or variable (':=') assignment; which one decides
// `stmt::is_variable`, which lowering and the emitter use to pick the
// right SV assignment operator.
stmt *parser::parse_assignment_statement()
{
    token target = expect(token_kind::identifier, "a signal or variable name");
    if (target.kind != token_kind::identifier) {
        recover_to_semicolon();
        return nullptr;
    }
    expr *index = nullptr;
    std::string_view field;
    if (accept(token_kind::left_paren)) {
        index = parse_expression();
        expect(token_kind::right_paren, "')'");
    } else if (accept(token_kind::dot)) {
        token field_tok = expect(token_kind::identifier, "a field name");
        field = field_tok.spelling;
    }
    bool is_variable = false;
    if (check(token_kind::colon_eq)) {
        is_variable = true;
        advance();
    } else if (check(token_kind::less_eq)) {
        advance();
    } else {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            std::format("expected '<=' or ':=' but found {}", describe(current_)));
        recover_to_semicolon();
        return nullptr;
    }
    expr *value = parse_expression();
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::assign;
    s->line = target.line;
    s->column = target.column;
    s->target = target.spelling;
    s->index = index;
    s->field = field;
    s->value = value;
    s->is_variable = is_variable;
    return s;
}

stmt *parser::parse_case_statement()
{
    token case_tok = expect(token_kind::kw_case, "'case'");
    expr *selector = parse_expression();
    expect(token_kind::kw_is, "'is'");

    std::vector<case_choice> choices;
    while (check(token_kind::kw_when)) {
        advance();
        case_choice choice;
        std::vector<expr *> values;
        if (accept(token_kind::kw_others)) {
            choice.is_others = true;
        } else {
            values.push_back(parse_expression());
            while (accept(token_kind::bar)) {
                values.push_back(parse_expression());
            }
        }
        expect(token_kind::arrow, "'=>'");
        choice.values = hb::common::make_array<expr *>(arena_, values);
        choice.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
        choices.push_back(choice);
    }
    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_case, "'case'");
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::case_stmt;
    s->line = case_tok.line;
    s->column = case_tok.column;
    s->selector = selector;
    s->cases = hb::common::make_array<case_choice>(arena_, choices);
    return s;
}

// Only the "wait until <condition>;" form is supported: it is the one
// idiom lowering recognizes as an alternative to a sensitivity list for
// a clocked process (docs/PLAN.md section 3, `wait-process` option).
// Unconditional, timed ('wait for') and signal-list ('wait on') waits
// are errors until something needs them.
stmt *parser::parse_wait_statement()
{
    token wait_tok = expect(token_kind::kw_wait, "'wait'");
    if (!accept(token_kind::kw_until)) {
        diagnostics_.report(
            hb::common::severity::error, {file_name_, wait_tok.line, wait_tok.column},
            "only 'wait until <condition>' is supported (unconditional, timed and signal-list "
            "waits are not)");
        recover_to_semicolon();
        return nullptr;
    }
    expr *condition = parse_expression();
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::wait_until;
    s->line = wait_tok.line;
    s->column = wait_tok.column;
    s->value = condition;
    return s;
}

// `t` is a string_literal token; its spelling includes the surrounding
// quotes, and VHDL escapes an embedded quote by doubling it ("" inside
// the literal) -- the only escape this grammar's string literals have.
// Copies the unescaped text into arena-owned storage (the arena, not the
// source text, owns it from here on) so the returned view stays valid.
std::string_view parser::unescape_string_literal(token t)
{
    std::string_view spelling = t.spelling;
    if (spelling.size() < 2) {
        return {};
    }
    std::string_view content = spelling.substr(1, spelling.size() - 2);
    std::string unescaped;
    unescaped.reserve(content.size());
    for (std::size_t i = 0; i < content.size(); ++i) {
        unescaped += content[i];
        if (content[i] == '"' && i + 1 < content.size() && content[i + 1] == '"') {
            ++i; // skip the second half of a doubled, escaped quote
        }
    }
    if (unescaped.empty()) {
        return {};
    }
    char *data = arena_.allocate_bytes(unescaped.size(), 1);
    std::memcpy(data, unescaped.data(), unescaped.size());
    return {data, unescaped.size()};
}

std::string_view parser::decode_based_bit_string(token t)
{
    std::string_view spelling = t.spelling;
    std::size_t quote = spelling.find('"');
    std::string_view content = spelling.substr(quote + 1, spelling.size() - quote - 2);
    char base = static_cast<char>(std::tolower(static_cast<unsigned char>(spelling[quote - 1])));
    int bits_per_digit = base == 'b' ? 1 : base == 'o' ? 3 : base == 'x' ? 4 : 0;
    if (bits_per_digit == 0) {
        diagnostics_.report(hb::common::severity::error, {file_name_, t.line, t.column},
                            std::format("'{}': decimal ('D') bit-string literals aren't "
                                        "supported yet",
                                        spelling));
        return {};
    }
    std::string bits;
    bits.reserve(content.size() * static_cast<std::size_t>(bits_per_digit));
    for (char c : content) {
        if (c == '_') {
            continue;
        }
        char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        int value = lc >= '0' && lc <= '9'   ? lc - '0'
                    : lc >= 'a' && lc <= 'f' ? 10 + (lc - 'a')
                                             : -1;
        if (value < 0 || value >= (1 << bits_per_digit)) {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, t.line, t.column},
                std::format("'{}' has a digit that isn't valid in its own base", spelling));
            return {};
        }
        for (int bit = bits_per_digit - 1; bit >= 0; --bit) {
            bits.push_back(((value >> bit) & 1) ? '1' : '0');
        }
    }
    if (bits.empty()) {
        diagnostics_.report(hb::common::severity::error, {file_name_, t.line, t.column},
                            std::format("'{}' has no digits", spelling));
        return {};
    }
    std::string quoted = std::format("\"{}\"", bits);
    char *data = arena_.allocate_bytes(quoted.size(), 1);
    std::memcpy(data, quoted.data(), quoted.size());
    return {data, quoted.size()};
}

// The optional '[report <string-literal>] [severity <level>];' tail an
// 'assert' statement shares between its sequential and concurrent forms
// (docs/CHECKLIST.md M4). Only a plain, literal report string is
// supported (see stmt_kind::assert_stmt's own doc comment); a severity
// level is a plain identifier matched against the four predefined names,
// not a general expression, since that's how real code always writes
// it. `message`/`has_message`/`severity` keep their caller's defaults
// (empty, false, `error`) when the corresponding clause is absent,
// matching VHDL's own defaults.
void parser::parse_report_and_severity(std::string_view &message, bool &has_message,
                                       severity_level &severity)
{
    if (accept(token_kind::kw_report)) {
        token lit = expect(token_kind::string_literal, "a string literal");
        if (lit.kind == token_kind::string_literal) {
            message = unescape_string_literal(lit);
            has_message = true;
        }
    }
    if (accept(token_kind::kw_severity)) {
        token level = expect(token_kind::identifier, "'note', 'warning', 'error' or 'failure'");
        if (level.kind == token_kind::identifier) {
            if (case_insensitive_equal(level.spelling, "note")) {
                severity = severity_level::note;
            } else if (case_insensitive_equal(level.spelling, "warning")) {
                severity = severity_level::warning;
            } else if (case_insensitive_equal(level.spelling, "error")) {
                severity = severity_level::error;
            } else if (case_insensitive_equal(level.spelling, "failure")) {
                severity = severity_level::failure;
            } else {
                diagnostics_.report(hb::common::severity::error,
                                    {file_name_, level.line, level.column},
                                    std::format("unknown severity level '{}' (expected 'note', "
                                                "'warning', 'error' or 'failure')",
                                                level.spelling));
            }
        }
    }
}

// 'assert' already confirmed (not yet consumed): 'assert <condition>
// [report <string-literal>] [severity <level>];', a sequential statement
// (docs/CHECKLIST.md M4); see parse_concurrent_assert_statement for the
// concurrent form.
stmt *parser::parse_assert_statement()
{
    token assert_tok = expect(token_kind::kw_assert, "'assert'");
    expr *condition = parse_expression();
    std::string_view message;
    bool has_message = false;
    severity_level severity = severity_level::error;
    parse_report_and_severity(message, has_message, severity);
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::assert_stmt;
    s->line = assert_tok.line;
    s->column = assert_tok.column;
    s->value = condition;
    s->assert_message = message;
    s->assert_has_message = has_message;
    s->assert_severity = severity;
    return s;
}

// 'return' already confirmed (not yet consumed): 'return <expr>;', a
// function body's only way to produce its result (docs/CHECKLIST.md
// M4's "subprograms"). A bare 'return;' with no value is only
// meaningful in a procedure, which isn't supported -- a clear,
// recovering error instead of silently accepted.
stmt *parser::parse_return_statement()
{
    token ret_tok = expect(token_kind::kw_return, "'return'");
    if (check(token_kind::semicolon)) {
        diagnostics_.report(hb::common::severity::error, {file_name_, ret_tok.line, ret_tok.column},
                            "a bare 'return;' with no value is only meaningful in a procedure, "
                            "which isn't supported yet; a function's 'return' always needs one");
        advance(); // the ';'
        return nullptr;
    }
    expr *value = parse_expression();
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::return_stmt;
    s->line = ret_tok.line;
    s->column = ret_tok.column;
    s->value = value;
    return s;
}

// 'assert' already confirmed (not yet consumed) by the caller's dispatch
// in parse_concurrent_statements: same grammar as the sequential form
// above, just as its own concurrent statement instead of inside a
// process (docs/CHECKLIST.md M4).
concurrent_assert parser::parse_concurrent_assert_statement()
{
    token assert_tok = expect(token_kind::kw_assert, "'assert'");
    expr *condition = parse_expression();
    std::string_view message;
    bool has_message = false;
    severity_level severity = severity_level::error;
    parse_report_and_severity(message, has_message, severity);
    expect(token_kind::semicolon, "';'");

    concurrent_assert a;
    a.condition = condition;
    a.assert_message = message;
    a.assert_has_message = has_message;
    a.assert_severity = severity;
    a.line = assert_tok.line;
    a.column = assert_tok.column;
    return a;
}

stmt *parser::parse_if_statement()
{
    expect(token_kind::kw_if, "'if'");
    std::vector<if_branch> branches;

    if_branch first;
    first.condition = parse_expression();
    expect(token_kind::kw_then, "'then'");
    first.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
    branches.push_back(first);

    while (check(token_kind::kw_elsif)) {
        advance();
        if_branch branch;
        branch.condition = parse_expression();
        expect(token_kind::kw_then, "'then'");
        branch.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
        branches.push_back(branch);
    }
    if (accept(token_kind::kw_else)) {
        if_branch branch; // condition stays nullptr: this is the 'else'
        branch.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
        branches.push_back(branch);
    }
    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_if, "'if'");
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::if_stmt;
    s->branches = hb::common::make_array<if_branch>(arena_, branches);
    return s;
}

stmt *parser::parse_sequential_statement()
{
    if (check(token_kind::kw_if)) {
        return parse_if_statement();
    }
    if (check(token_kind::kw_case)) {
        return parse_case_statement();
    }
    if (check(token_kind::kw_wait)) {
        return parse_wait_statement();
    }
    if (check(token_kind::kw_assert)) {
        return parse_assert_statement();
    }
    if (check(token_kind::kw_return)) {
        return parse_return_statement();
    }
    if (check(token_kind::kw_for)) {
        return parse_for_loop_statement();
    }
    if (check(token_kind::identifier)) {
        return parse_assignment_statement();
    }
    diagnostics_.report(
        hb::common::severity::error, {file_name_, current_.line, current_.column},
        std::format("unsupported statement {} (only signal/variable assignment, 'if', 'case', "
                    "'wait until', 'assert', 'return' and 'for ... loop' are supported until "
                    "later milestones)",
                    describe(current_)));
    recover_to_semicolon();
    return nullptr;
}

std::vector<stmt *> parser::parse_sequential_statements()
{
    std::vector<stmt *> result;
    while (!check(token_kind::kw_elsif) && !check(token_kind::kw_else) &&
           !check(token_kind::kw_when) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (stmt *s = parse_sequential_statement()) {
            result.push_back(s);
        }
    }
    return result;
}

std::vector<std::string_view> parser::parse_sensitivity_list()
{
    std::vector<std::string_view> names;
    if (accept(token_kind::kw_all)) {
        names.emplace_back("all"); // VHDL-2008 process(all); not a real signal name
        return names;
    }
    token first = expect(token_kind::identifier, "a signal name");
    if (first.kind == token_kind::identifier) {
        names.push_back(first.spelling);
    }
    while (accept(token_kind::comma)) {
        token next = expect(token_kind::identifier, "a signal name");
        if (next.kind == token_kind::identifier) {
            names.push_back(next.spelling);
        }
    }
    return names;
}

process_stmt parser::parse_process_statement()
{
    expect(token_kind::kw_process, "'process'");
    std::vector<std::string_view> sensitivity;
    if (accept(token_kind::left_paren)) {
        sensitivity = parse_sensitivity_list();
        expect(token_kind::right_paren, "')'");
    }
    accept(token_kind::kw_is); // optional

    std::vector<variable_decl> locals;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_variable)) {
            parse_variable_declaration(locals);
            continue;
        }
        diagnostics_.report(
            hb::common::severity::error, {file_name_, current_.line, current_.column},
            std::format("unsupported process declaration {} (only 'variable' is supported "
                        "until later milestones)",
                        describe(current_)));
        recover_to_semicolon();
    }
    expect(token_kind::kw_begin, "'begin'");
    std::vector<stmt *> body = parse_sequential_statements();
    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_process, "'process'");
    accept(token_kind::identifier); // optional trailing label, not checked against the leading one

    expect(token_kind::semicolon, "';'");

    process_stmt result;
    result.sensitivity = hb::common::make_array<std::string_view>(arena_, sensitivity);
    result.locals = hb::common::make_array<variable_decl>(arena_, locals);
    result.body = hb::common::make_array<stmt *>(arena_, body);
    return result;
}

// 'when' already seen (not yet consumed) right after `first_value`:
// parses the rest of a conditional signal assignment's waveform chain,
// 'when <condition> else <next waveform>', where <next waveform> is
// either the chain's final (when-less) default value or another
// 'when'/'else' link, recursively. Only meaningful for a *concurrent*
// signal assignment (VHDL has no such form inside a process, which uses
// 'if'/'case' instead), so this is called only from
// parse_concurrent_statements, not from parse_expression() itself.
expr *parser::parse_conditional_waveform_rest(expr *first_value)
{
    expect(token_kind::kw_when, "'when'");
    expr *condition = parse_expression();
    auto *node = arena_.make<expr>();
    node->kind = expr_kind::cond;
    node->line = first_value->line;
    node->column = first_value->column;
    node->a = condition;
    node->b = first_value;
    if (!accept(token_kind::kw_else)) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected 'else' after 'when' in a conditional signal assignment");
        return node;
    }
    expr *next_value = parse_expression();
    node->c = check(token_kind::kw_when) ? parse_conditional_waveform_rest(next_value) : next_value;
    return node;
}

// One item of a 'generic map ( ... )' or 'port map ( ... )' association
// list: '<formal> => <actual>' (named) or a bare '<actual>'
// (positional, `formal_name` left empty). A named item's formal is
// always a bare name here (partial association, e.g. 'formal(3) =>
// ..', isn't supported yet) -- indistinguishable from a positional
// actual until '=>' either does or doesn't follow, so this always
// parses one expression first (parse_expression() stops right before
// '=>' either way: it isn't a valid expression operator) and only then
// decides which one `first` actually was.
association_item parser::parse_association_item()
{
    association_item item;
    item.line = current_.line;
    item.column = current_.column;
    if (accept(token_kind::kw_open)) {
        item.is_open = true;
        return item;
    }
    expr *first = parse_expression();
    if (accept(token_kind::arrow)) {
        if (first->kind != expr_kind::name) {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, first->line, first->column},
                "a generic or port map's formal must be a plain name (partial association "
                "isn't supported yet)");
        } else {
            item.formal_name = first->text;
        }
        if (accept(token_kind::kw_open)) {
            item.is_open = true;
            return item;
        }
        item.actual = parse_expression();
        return item;
    }
    item.actual = first;
    return item;
}

void parser::parse_association_list(std::vector<association_item> &out)
{
    while (!check(token_kind::right_paren) && !check(token_kind::end_of_file)) {
        out.push_back(parse_association_item());
        if (!accept(token_kind::comma)) {
            break;
        }
    }
}

// 'entity' already confirmed (not yet consumed) by the caller's dispatch
// in parse_concurrent_statements: 'label : entity [<library>.]<name>
// [generic map ( ... )] [port map ( ... )];' -- the modern, no-
// 'component'-declaration-needed instantiation form (see instance_decl).
instance_decl parser::parse_instance_statement(token label)
{
    expect(token_kind::kw_entity, "'entity'");
    token name1 = expect(token_kind::identifier, "a library name");
    std::string_view entity_name = name1.spelling;
    if (accept(token_kind::dot)) {
        // name1 was a library prefix (e.g. 'work'), not the entity name
        // itself -- every input file is one flat entity namespace
        // regardless of library, same as a package name already is
        // (docs/CHECKLIST.md's "dependency search"), so the library
        // name itself is accepted but otherwise ignored, whatever it
        // is.
        token name2 = expect(token_kind::identifier, "an entity name after '.'");
        entity_name = name2.spelling;
    } else {
        // Checked directly against GHDL: a direct entity instantiation's
        // name is a library-qualified selected name, never a bare one --
        // unlike a VHDL *component* instantiation's name, which can be
        // bare because it refers to a local 'component' declaration
        // instead of a library unit (not supported yet; see the caller's
        // dispatch in parse_concurrent_statements). Recovers by treating
        // the bare name as the entity name anyway, so the rest of the
        // statement still parses and doesn't mask further errors.
        diagnostics_.report(hb::common::severity::error, {file_name_, name1.line, name1.column},
                            std::format("a direct entity instantiation needs a library-"
                                        "qualified name, e.g. 'entity work.{}', not a bare one",
                                        name1.spelling));
    }
    std::string_view architecture_name;
    if (accept(token_kind::left_paren)) {
        token arch = expect(token_kind::identifier, "an architecture name");
        architecture_name = arch.spelling;
        expect(token_kind::right_paren, "')'");
    }
    std::vector<association_item> generics;
    if (accept(token_kind::kw_generic)) {
        expect(token_kind::kw_map, "'map'");
        expect(token_kind::left_paren, "'('");
        parse_association_list(generics);
        expect(token_kind::right_paren, "')'");
    }
    std::vector<association_item> ports;
    if (accept(token_kind::kw_port)) {
        expect(token_kind::kw_map, "'map'");
        expect(token_kind::left_paren, "'('");
        parse_association_list(ports);
        expect(token_kind::right_paren, "')'");
    }
    expect(token_kind::semicolon, "';'");

    instance_decl inst;
    inst.label = label.spelling;
    inst.entity_name = entity_name;
    inst.architecture_name = architecture_name;
    inst.generic_map = hb::common::make_array<association_item>(arena_, generics);
    inst.port_map = hb::common::make_array<association_item>(arena_, ports);
    inst.line = label.line;
    inst.column = label.column;
    return inst;
}

// 'component' keyword, if present, already consumed by the caller:
// 'label : [component] <name> [generic map ( ... )] [port map (
// ... )];' -- the historical component-instantiation form, checked
// against a 'component_decl' in the same architecture, not an entity
// directly (see instance_decl's own doc comment for the binding rule
// lowering applies).
instance_decl parser::parse_component_instance_statement(token label)
{
    token name = expect(token_kind::identifier, "a component name");
    std::vector<association_item> generics;
    if (accept(token_kind::kw_generic)) {
        expect(token_kind::kw_map, "'map'");
        expect(token_kind::left_paren, "'('");
        parse_association_list(generics);
        expect(token_kind::right_paren, "')'");
    }
    std::vector<association_item> ports;
    if (accept(token_kind::kw_port)) {
        expect(token_kind::kw_map, "'map'");
        expect(token_kind::left_paren, "'('");
        parse_association_list(ports);
        expect(token_kind::right_paren, "')'");
    }
    expect(token_kind::semicolon, "';'");

    instance_decl inst;
    inst.label = label.spelling;
    inst.entity_name = name.spelling;
    inst.is_component = true;
    inst.generic_map = hb::common::make_array<association_item>(arena_, generics);
    inst.port_map = hb::common::make_array<association_item>(arena_, ports);
    inst.line = label.line;
    inst.column = label.column;
    return inst;
}

// Parses a generate statement's own concurrent part via the same
// parse_concurrent_statements every other concurrent region uses
// (declared below), then reports (but still returns what it got)
// anything beyond this first slice's narrow scope for one: a process, a
// nested block, or a further nested generate statement.
generate_body parser::parse_generate_body(std::string_view what)
{
    std::vector<concurrent_assign> assigns;
    std::vector<process_stmt> processes;
    std::vector<instance_decl> instances;
    std::vector<block_decl> blocks;
    std::vector<for_generate_decl> for_generates;
    std::vector<if_generate_decl> if_generates;
    std::vector<concurrent_assert> asserts;
    parse_concurrent_statements(assigns, processes, instances, blocks, for_generates, if_generates,
                                asserts);
    if (!processes.empty() || !blocks.empty() || !for_generates.empty() || !if_generates.empty() ||
        !asserts.empty()) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            std::format("a {} body may only contain concurrent signal "
                                        "assignments and instance statements until later "
                                        "milestones",
                                        what));
    }
    generate_body body;
    body.assigns = hb::common::make_array<concurrent_assign>(arena_, assigns);
    body.instances = hb::common::make_array<instance_decl>(arena_, instances);
    return body;
}

// 'for' already confirmed (not yet consumed) by the caller's dispatch:
// 'label : for <var> in <bound> to|downto <bound> generate ... end
// generate [<label>];'. See parse_range_bound for what a <bound> can be
// (the same shape every other range in this parser already resolves).
for_generate_decl parser::parse_for_generate_statement(token label)
{
    expect(token_kind::kw_for, "'for'");
    token var = expect(token_kind::identifier, "a loop variable name");
    expect(token_kind::kw_in, "'in'");

    int first_bound = 0;
    std::string_view first_name;
    int first_line = 0;
    int first_column = 0;
    token last = current_;
    bool got_first = parse_range_bound(first_bound, first_name, first_line, first_column, last);

    bool ascending = false;
    int second_bound = 0;
    std::string_view second_name;
    int second_line = 0;
    int second_column = 0;
    bool got_second = false;
    if (got_first && (check(token_kind::kw_downto) || check(token_kind::kw_to))) {
        ascending = check(token_kind::kw_to);
        advance();
        got_second = parse_range_bound(second_bound, second_name, second_line, second_column, last);
    }
    if (!got_first || !got_second) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected '<bound> to|downto <bound>' in a for-generate's range");
    }
    expect(token_kind::kw_generate, "'generate'");

    generate_body body = parse_generate_body("for-generate");

    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_generate, "'generate'");
    check_optional_end_label(label.spelling);
    expect(token_kind::semicolon, "';'");

    for_generate_decl decl;
    decl.label = label.spelling;
    decl.var_name = var.spelling;
    decl.ascending = ascending;
    decl.first_bound = first_bound;
    decl.first_bound_name = first_name;
    decl.first_bound_line = first_line;
    decl.first_bound_column = first_column;
    decl.second_bound = second_bound;
    decl.second_bound_name = second_name;
    decl.second_bound_line = second_line;
    decl.second_bound_column = second_column;
    decl.body = body;
    decl.line = label.line;
    decl.column = label.column;
    return decl;
}

// 'for' already confirmed (not yet consumed) by the caller's dispatch:
// 'for <var> in <bound> to|downto <bound> loop <sequential statements>
// end loop;' -- the *sequential* form (inside a process or function
// body), unlike parse_for_generate_statement's concurrent one above;
// see stmt_kind::for_loop's own doc comment. No label is supported
// (only the common, unlabeled form NEORV32 and real code overwhelmingly
// use), so unlike that one, there's no optional 'end loop <label>;' to
// check either.
stmt *parser::parse_for_loop_statement()
{
    token for_tok = expect(token_kind::kw_for, "'for'");
    token var = expect(token_kind::identifier, "a loop variable name");
    expect(token_kind::kw_in, "'in'");

    int first_bound = 0;
    std::string_view first_name;
    std::string_view first_attribute_base;
    expr *first_bound_expr = nullptr;
    int first_line = 0;
    int first_column = 0;
    token last = current_;
    bool got_first = parse_range_bound(first_bound, first_name, first_line, first_column, last);
    if (!got_first) {
        // Neither a literal nor a bare name (with an optional offset):
        // a general expression, e.g. '(d'length/4)-1' -- parse_range_bound
        // peeked and consumed nothing on this path, so starting fresh
        // here is always safe.
        first_bound_expr = parse_expression();
        got_first = true;
    }

    // '<name>'range' (the whole loop range) or '<name>'length [+N|-N]'
    // (one ordinary bound, checked below) -- checked right here, since
    // parse_range_bound's own identifier branch already stops exactly
    // before a following apostrophe (it only ever looks for a '+'/'-'
    // offset next), leaving it for this check with nothing to rewind.
    if (got_first && !first_name.empty() && check(token_kind::apostrophe)) {
        advance();
        // 'range' is a reserved keyword, not a plain identifier, unlike
        // every other attribute name (e.g. 'length) -- checked for
        // directly since this is the one spot that ever needs it.
        token attr = check(token_kind::kw_range)
                         ? advance()
                         : expect(token_kind::identifier, "an attribute name");
        if (case_insensitive_equal(attr.spelling, "range")) {
            expect(token_kind::kw_loop, "'loop'");
            std::vector<stmt *> range_body = parse_sequential_statements();
            expect(token_kind::kw_end, "'end'");
            expect(token_kind::kw_loop, "'loop'");
            expect(token_kind::semicolon, "';'");

            auto *range_node = arena_.make<stmt>();
            range_node->kind = stmt_kind::for_loop;
            range_node->line = for_tok.line;
            range_node->column = for_tok.column;
            range_node->loop_var = var.spelling;
            range_node->loop_range_attribute_base = first_name;
            range_node->body = hb::common::make_array<stmt *>(arena_, range_body);
            return range_node;
        }
        if (!case_insensitive_equal(attr.spelling, "length")) {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, attr.line, attr.column},
                std::format("'{}' is not supported in a for loop's range (only 'range' or "
                            "'length' is)",
                            attr.spelling));
        }
        first_attribute_base = first_name;
        first_name = {};
        last = attr;
        if (check(token_kind::plus) || check(token_kind::minus)) {
            bool negative = check(token_kind::minus);
            advance();
            if (check(token_kind::decimal_literal)) {
                token offset = advance();
                last = offset;
                first_bound = parse_decimal_literal_value(offset.spelling);
                if (negative) {
                    first_bound = -first_bound;
                }
            }
        }
    }

    bool ascending = false;
    int second_bound = 0;
    std::string_view second_name;
    std::string_view second_attribute_base;
    expr *second_bound_expr = nullptr;
    int second_line = 0;
    int second_column = 0;
    bool got_second = false;
    if (got_first && (check(token_kind::kw_downto) || check(token_kind::kw_to))) {
        ascending = check(token_kind::kw_to);
        advance();
        got_second = parse_range_bound_with_length(second_bound, second_name, second_attribute_base,
                                                   second_line, second_column, last);
        if (!got_second) {
            // Same general-expression fallback as the first bound above.
            second_bound_expr = parse_expression();
            got_second = true;
        }
    }
    if (!got_first || !got_second) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected '<bound> to|downto <bound>' in a for loop's range");
    }
    expect(token_kind::kw_loop, "'loop'");

    std::vector<stmt *> body = parse_sequential_statements();

    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_loop, "'loop'");
    expect(token_kind::semicolon, "';'");

    auto *node = arena_.make<stmt>();
    node->kind = stmt_kind::for_loop;
    node->line = for_tok.line;
    node->column = for_tok.column;
    node->loop_var = var.spelling;
    node->loop_ascending = ascending;
    node->loop_first_bound = first_bound;
    node->loop_first_bound_name = first_name;
    node->loop_first_bound_line = first_line;
    node->loop_first_bound_column = first_column;
    node->loop_first_bound_attribute_base = first_attribute_base;
    node->loop_first_bound_expr = first_bound_expr;
    node->loop_second_bound = second_bound;
    node->loop_second_bound_name = second_name;
    node->loop_second_bound_line = second_line;
    node->loop_second_bound_column = second_column;
    node->loop_second_bound_attribute_base = second_attribute_base;
    node->loop_second_bound_expr = second_bound_expr;
    node->body = hb::common::make_array<stmt *>(arena_, body);
    return node;
}

// 'if' already confirmed (not yet consumed) by the caller's dispatch:
// 'label : if <condition> generate ... [elsif <condition> generate
// ...] [else generate ...] end generate [<label>];'.
if_generate_decl parser::parse_if_generate_statement(token label)
{
    std::vector<if_generate_branch> branches;
    expect(token_kind::kw_if, "'if'");
    while (true) {
        expr *condition = parse_expression();
        expect(token_kind::kw_generate, "'generate'");
        if_generate_branch branch;
        branch.condition = condition;
        branch.body = parse_generate_body("if-generate");
        branches.push_back(branch);
        if (!accept(token_kind::kw_elsif)) {
            break;
        }
    }
    if (accept(token_kind::kw_else)) {
        expect(token_kind::kw_generate, "'generate'");
        if_generate_branch branch; // condition stays null: the final 'else'
        branch.body = parse_generate_body("if-generate");
        branches.push_back(branch);
    }
    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_generate, "'generate'");
    check_optional_end_label(label.spelling);
    expect(token_kind::semicolon, "';'");

    if_generate_decl decl;
    decl.label = label.spelling;
    decl.branches = hb::common::make_array<if_generate_branch>(arena_, branches);
    decl.line = label.line;
    decl.column = label.column;
    return decl;
}

// 'block' already confirmed (not yet consumed) by the caller's
// dispatch: 'label : block [is] <declarative part> begin <concurrent
// statements> end block [<label>];'.
block_decl parser::parse_block_statement(token label)
{
    expect(token_kind::kw_block, "'block'");
    if (check(token_kind::left_paren)) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "a guarded block ('block (<expr>)') is not supported yet; only a "
                            "plain, unguarded block is");
        advance(); // the guard's own '('
        int depth = 1;
        while (depth > 0 && !check(token_kind::end_of_file)) {
            if (check(token_kind::left_paren)) {
                ++depth;
            } else if (check(token_kind::right_paren)) {
                --depth;
            }
            advance();
        }
    }
    accept(token_kind::kw_is);

    std::vector<signal_decl> signals;
    std::vector<type_decl> types;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_signal)) {
            parse_signal_declaration(signals);
        } else if (check(token_kind::kw_type)) {
            parse_type_declaration(types);
        } else {
            diagnostics_.report(hb::common::severity::error,
                                {file_name_, current_.line, current_.column},
                                std::format("unsupported declaration {} (only signals and "
                                            "enumeration types are supported in a block until "
                                            "later milestones)",
                                            describe(current_)));
            recover_to_semicolon();
        }
    }
    expect(token_kind::kw_begin, "'begin'");

    std::vector<concurrent_assign> assigns;
    std::vector<process_stmt> processes;
    std::vector<instance_decl> instances;
    std::vector<block_decl> nested_blocks;
    std::vector<for_generate_decl> nested_for_generates;
    std::vector<if_generate_decl> nested_if_generates;
    std::vector<concurrent_assert> asserts;
    parse_concurrent_statements(assigns, processes, instances, nested_blocks, nested_for_generates,
                                nested_if_generates, asserts);
    if (!nested_blocks.empty() || !nested_for_generates.empty() || !nested_if_generates.empty()) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "a block may not itself contain a nested block or generate "
                            "statement yet");
    }

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_block);
    check_optional_end_label(label.spelling);
    expect(token_kind::semicolon, "';'");

    block_decl decl;
    decl.label = label.spelling;
    decl.types = hb::common::make_array<type_decl>(arena_, types);
    decl.signals = hb::common::make_array<signal_decl>(arena_, signals);
    decl.assigns = hb::common::make_array<concurrent_assign>(arena_, assigns);
    decl.processes = hb::common::make_array<process_stmt>(arena_, processes);
    decl.instances = hb::common::make_array<instance_decl>(arena_, instances);
    decl.asserts = hb::common::make_array<concurrent_assert>(arena_, asserts);
    decl.line = label.line;
    decl.column = label.column;
    return decl;
}

void parser::parse_concurrent_statements(std::vector<concurrent_assign> &assigns,
                                         std::vector<process_stmt> &processes,
                                         std::vector<instance_decl> &instances,
                                         std::vector<block_decl> &blocks,
                                         std::vector<for_generate_decl> &for_generates,
                                         std::vector<if_generate_decl> &if_generates,
                                         std::vector<concurrent_assert> &asserts)
{
    // 'elsif'/'else' also end this region when it's one arm of an
    // if-generate statement (parse_if_generate_statement): neither ever
    // starts a legitimate concurrent statement on its own, so stopping
    // here for them too is never a loss for any other caller.
    while (!check(token_kind::kw_end) && !check(token_kind::kw_elsif) &&
           !check(token_kind::kw_else) && !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_process)) {
            processes.push_back(parse_process_statement());
            continue;
        }
        if (check(token_kind::kw_assert)) {
            // Never labeled (same deliberate scope as a plain concurrent
            // signal assignment, which also isn't supported with a
            // label yet): real code essentially never labels an
            // assertion, and this keeps the grammar unambiguous with no
            // extra lookahead.
            asserts.push_back(parse_concurrent_assert_statement());
            continue;
        }
        if (check(token_kind::identifier)) {
            token first = advance();
            if (accept(token_kind::colon)) {
                // A label: a labeled 'process', a direct entity or
                // component instantiation (instance_decl), a block
                // statement, or a 'for'/'if' generate statement.
                if (check(token_kind::kw_process)) {
                    processes.push_back(parse_process_statement());
                } else if (check(token_kind::kw_entity)) {
                    instances.push_back(parse_instance_statement(first));
                } else if (check(token_kind::kw_block)) {
                    blocks.push_back(parse_block_statement(first));
                } else if (check(token_kind::kw_for)) {
                    for_generates.push_back(parse_for_generate_statement(first));
                } else if (check(token_kind::kw_if)) {
                    if_generates.push_back(parse_if_generate_statement(first));
                } else if (check(token_kind::kw_component)) {
                    advance(); // the optional 'component' keyword
                    instances.push_back(parse_component_instance_statement(first));
                } else if (check(token_kind::identifier)) {
                    // No distinguishing keyword at all: VHDL allows a
                    // component instantiation's own 'component' keyword
                    // to be omitted entirely, and nothing else concurrent
                    // this parser supports can start with a bare name
                    // here (a procedure call is not supported), so this
                    // is unambiguous.
                    instances.push_back(parse_component_instance_statement(first));
                } else {
                    diagnostics_.report(
                        hb::common::severity::error, {file_name_, first.line, first.column},
                        "unsupported labeled concurrent statement (only 'process', an 'entity' "
                        "or component instantiation, 'block' and 'for'/'if' generate are "
                        "supported until later milestones)");
                    recover_to_semicolon();
                }
                continue;
            }
            expr *index = nullptr;
            std::string_view field;
            if (accept(token_kind::left_paren)) {
                index = parse_expression();
                expect(token_kind::right_paren, "')'");
            } else if (accept(token_kind::dot)) {
                token field_tok = expect(token_kind::identifier, "a field name");
                field = field_tok.spelling;
            }
            token op = expect(token_kind::less_eq, "'<='");
            if (op.kind != token_kind::less_eq) {
                recover_to_semicolon();
                continue;
            }
            expr *value = parse_expression();
            if (check(token_kind::kw_when)) {
                value = parse_conditional_waveform_rest(value);
            }
            expect(token_kind::semicolon, "';'");
            concurrent_assign ca;
            ca.target = first.spelling;
            ca.index = index;
            ca.field = field;
            ca.line = first.line;
            ca.column = first.column;
            ca.value = value;
            assigns.push_back(ca);
            continue;
        }
        diagnostics_.report(
            hb::common::severity::error, {file_name_, current_.line, current_.column},
            std::format("unsupported concurrent statement {} (only signal assignment and "
                        "'process' are supported until later milestones)",
                        describe(current_)));
        recover_to_semicolon();
    }
}

// A context clause: zero or more 'library <name>[, <name>]*;' (recorded
// nowhere -- there is no real library management yet, only `work` and
// the always-available `ieee`/`std`) and 'use <name>.<rest...>;' items,
// applying to the one primary or secondary unit that immediately follows
// (VHDL's actual scoping rule, not "for the rest of the file"). A `use`
// naming the `ieee` or `std` library is std_logic_1164/numeric_std,
// already built in, and is not recorded; anything else names a user
// package, recorded by its second dotted component (the package name).
std::vector<use_ref> parser::parse_context_clause()
{
    std::vector<use_ref> used;
    while (check(token_kind::kw_library) || check(token_kind::kw_use)) {
        if (accept(token_kind::kw_library)) {
            parse_identifier_list();
            expect(token_kind::semicolon, "';'");
            continue;
        }
        advance(); // 'use'
        std::vector<token> components;
        token first = expect(token_kind::identifier, "a library name");
        if (first.kind == token_kind::identifier) {
            components.push_back(first);
        }
        while (accept(token_kind::dot)) {
            if (accept(token_kind::kw_all)) {
                break;
            }
            token next = expect(token_kind::identifier, "a selected name");
            if (next.kind == token_kind::identifier) {
                components.push_back(next);
            } else {
                break;
            }
        }
        expect(token_kind::semicolon, "';'");
        if (components.size() < 2) {
            diagnostics_.report(hb::common::severity::error, {file_name_, first.line, first.column},
                                "unsupported 'use' clause (expected "
                                "'use <library>.<package>.all;' or similar)");
            continue;
        }
        if (!case_insensitive_equal(components[0].spelling, "ieee") &&
            !case_insensitive_equal(components[0].spelling, "std")) {
            used.push_back(
                use_ref{components[1].spelling, components[1].line, components[1].column});
        }
    }
    return used;
}

void parser::parse_constant_declaration(std::vector<constant_decl> &out, bool require_value)
{
    expect(token_kind::kw_constant, "'constant'");
    std::vector<token> names = parse_identifier_list();
    expect(token_kind::colon, "':'");
    subtype_indication type = parse_subtype_indication();
    expr *value = nullptr;
    if (accept(token_kind::colon_eq)) {
        value = parse_initial_value();
    } else if (require_value && !names.empty()) {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, names[0].line, names[0].column},
                            std::format("constant '{}' needs a value here", names[0].spelling));
    }
    expect(token_kind::semicolon, "';'");
    for (const token &name : names) {
        out.push_back(constant_decl{name.spelling, type, value, name.line, name.column});
    }
}

entity_decl *parser::parse_entity()
{
    expect(token_kind::kw_entity, "'entity'");
    token name = expect(token_kind::identifier, "an entity name");
    if (name.kind != token_kind::identifier) {
        recover_to_semicolon();
        return nullptr;
    }
    expect(token_kind::kw_is, "'is'");

    std::vector<generic_decl> generics;
    if (accept(token_kind::kw_generic)) {
        expect(token_kind::left_paren, "'('");
        parse_generic_clause(generics);
        expect(token_kind::right_paren, "')'");
        expect(token_kind::semicolon, "';'");
    }

    std::vector<port_decl> ports;
    if (accept(token_kind::kw_port)) {
        expect(token_kind::left_paren, "'('");
        ports = parse_port_clause();
        expect(token_kind::right_paren, "')'");
        expect(token_kind::semicolon, "';'");
    }

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_entity);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    auto *decl = arena_.make<entity_decl>();
    decl->name = name.spelling;
    decl->line = name.line;
    decl->column = name.column;
    decl->generics = hb::common::make_array<generic_decl>(arena_, generics);
    decl->ports = hb::common::make_array<port_decl>(arena_, ports);
    return decl;
}

architecture_decl *parser::parse_architecture()
{
    expect(token_kind::kw_architecture, "'architecture'");
    token name = expect(token_kind::identifier, "an architecture name");
    if (name.kind != token_kind::identifier) {
        recover_to_semicolon();
        return nullptr;
    }
    expect(token_kind::kw_of, "'of'");
    token entity_name = expect(token_kind::identifier, "an entity name");
    expect(token_kind::kw_is, "'is'");

    std::vector<signal_decl> signals;
    std::vector<type_decl> types;
    std::vector<component_decl> components;
    std::vector<shared_variable_decl> shared_variables;
    std::vector<function_decl> functions;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_signal)) {
            parse_signal_declaration(signals);
        } else if (check(token_kind::kw_type)) {
            parse_type_declaration(types);
        } else if (check(token_kind::kw_component)) {
            components.push_back(parse_component_declaration());
        } else if (check(token_kind::kw_shared)) {
            parse_shared_variable_declaration(shared_variables);
        } else if (check(token_kind::kw_function)) {
            functions.push_back(parse_function_declaration());
        } else {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, current_.line, current_.column},
                std::format("unsupported declaration {} (only signals, enumeration/array types, "
                            "component declarations, shared variables and functions are "
                            "supported until later milestones)",
                            describe(current_)));
            recover_to_semicolon();
        }
    }
    expect(token_kind::kw_begin, "'begin'");

    std::vector<concurrent_assign> assigns;
    std::vector<process_stmt> processes;
    std::vector<instance_decl> instances;
    std::vector<block_decl> blocks;
    std::vector<for_generate_decl> for_generates;
    std::vector<if_generate_decl> if_generates;
    std::vector<concurrent_assert> asserts;
    parse_concurrent_statements(assigns, processes, instances, blocks, for_generates, if_generates,
                                asserts);

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_architecture);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    auto *decl = arena_.make<architecture_decl>();
    decl->name = name.spelling;
    decl->line = name.line;
    decl->column = name.column;
    decl->entity_name = entity_name.spelling;
    decl->types = hb::common::make_array<type_decl>(arena_, types);
    decl->components = hb::common::make_array<component_decl>(arena_, components);
    decl->signals = hb::common::make_array<signal_decl>(arena_, signals);
    decl->shared_variables = hb::common::make_array<shared_variable_decl>(arena_, shared_variables);
    decl->functions = hb::common::make_array<function_decl>(arena_, functions);
    decl->assigns = hb::common::make_array<concurrent_assign>(arena_, assigns);
    decl->processes = hb::common::make_array<process_stmt>(arena_, processes);
    decl->instances = hb::common::make_array<instance_decl>(arena_, instances);
    decl->blocks = hb::common::make_array<block_decl>(arena_, blocks);
    decl->for_generates = hb::common::make_array<for_generate_decl>(arena_, for_generates);
    decl->if_generates = hb::common::make_array<if_generate_decl>(arena_, if_generates);
    decl->asserts = hb::common::make_array<concurrent_assert>(arena_, asserts);
    return decl;
}

// 'package' already consumed by the dispatcher in parse_design_file.
package_decl *parser::parse_package_decl_rest()
{
    token name = expect(token_kind::identifier, "a package name");
    if (name.kind != token_kind::identifier) {
        recover_to_semicolon();
        return nullptr;
    }
    expect(token_kind::kw_is, "'is'");

    std::vector<constant_decl> constants;
    std::vector<type_decl> types;
    std::vector<function_decl> functions;
    std::vector<component_decl> components;
    while (!check(token_kind::kw_end) && !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_constant)) {
            parse_constant_declaration(constants, /*require_value=*/false);
        } else if (check(token_kind::kw_type)) {
            parse_type_declaration(types);
        } else if (check(token_kind::kw_function)) {
            functions.push_back(parse_function_prototype());
        } else if (check(token_kind::kw_component)) {
            components.push_back(parse_component_declaration());
        } else {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, current_.line, current_.column},
                std::format("unsupported package declaration {} (only 'constant', 'type', "
                            "'function' and 'component' are supported until later milestones)",
                            describe(current_)));
            recover_to_semicolon();
        }
    }
    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_package);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    auto *decl = arena_.make<package_decl>();
    decl->name = name.spelling;
    decl->line = name.line;
    decl->column = name.column;
    decl->constants = hb::common::make_array<constant_decl>(arena_, constants);
    decl->types = hb::common::make_array<type_decl>(arena_, types);
    decl->functions = hb::common::make_array<function_decl>(arena_, functions);
    decl->components = hb::common::make_array<component_decl>(arena_, components);
    return decl;
}

// 'package body' already consumed by the dispatcher in parse_design_file.
package_body *parser::parse_package_body_rest()
{
    token name = expect(token_kind::identifier, "a package name");
    if (name.kind != token_kind::identifier) {
        recover_to_semicolon();
        return nullptr;
    }
    expect(token_kind::kw_is, "'is'");

    std::vector<constant_decl> constants;
    std::vector<function_decl> functions;
    while (!check(token_kind::kw_end) && !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_constant)) {
            parse_constant_declaration(constants, /*require_value=*/true);
        } else if (check(token_kind::kw_function)) {
            functions.push_back(parse_function_declaration());
        } else {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, current_.line, current_.column},
                std::format("unsupported package body declaration {} (only 'constant' and "
                            "'function' are supported until later milestones)",
                            describe(current_)));
            recover_to_semicolon();
        }
    }
    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_package);
    accept(token_kind::kw_body);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    auto *body = arena_.make<package_body>();
    body->name = name.spelling;
    body->functions = hb::common::make_array<function_decl>(arena_, functions);
    body->constants = hb::common::make_array<constant_decl>(arena_, constants);
    return body;
}

design_file parser::parse_design_file()
{
    std::vector<entity_decl *> entities;
    std::vector<architecture_decl *> architectures;
    std::vector<package_decl *> packages;
    std::vector<package_body *> package_bodies;

    while (!check(token_kind::end_of_file)) {
        std::vector<use_ref> used_packages = parse_context_clause();
        if (check(token_kind::kw_entity)) {
            if (entity_decl *e = parse_entity()) {
                e->used_packages = hb::common::make_array<use_ref>(arena_, used_packages);
                entities.push_back(e);
            }
        } else if (check(token_kind::kw_architecture)) {
            if (architecture_decl *a = parse_architecture()) {
                a->used_packages = hb::common::make_array<use_ref>(arena_, used_packages);
                architectures.push_back(a);
            }
        } else if (check(token_kind::kw_package)) {
            advance();
            if (accept(token_kind::kw_body)) {
                if (package_body *b = parse_package_body_rest()) {
                    package_bodies.push_back(b);
                }
            } else {
                if (package_decl *p = parse_package_decl_rest()) {
                    packages.push_back(p);
                }
            }
        } else {
            diagnostics_.report(
                hb::common::severity::error, {file_name_, current_.line, current_.column},
                std::format("expected {}, {} or {} but found {}",
                            token_kind_name(token_kind::kw_entity),
                            token_kind_name(token_kind::kw_architecture),
                            token_kind_name(token_kind::kw_package), describe(current_)));
            advance();
        }
    }

    design_file file;
    file.entities = hb::common::make_array<entity_decl *>(arena_, entities);
    file.architectures = hb::common::make_array<architecture_decl *>(arena_, architectures);
    file.packages = hb::common::make_array<package_decl *>(arena_, packages);
    file.package_bodies = hb::common::make_array<package_body *>(arena_, package_bodies);
    return file;
}

} // namespace hb::vhdl
