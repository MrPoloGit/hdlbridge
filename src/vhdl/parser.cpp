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

// Recovers from a malformed declaration or statement by scanning to the next ';' (consumed) or a
// structural keyword (left for the caller). Always advances at least once before EOF, even on such
// a keyword: a caller whose loop guard doesn't exclude it would spin forever re-reporting.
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

// A range bound: a plain decimal literal, or a package-constant name with an optional "+ N"/"- N"
// offset (e.g. "WIDTH - 1"). Returns false, consuming nothing further, if the tokens match neither,
// so the caller can skip raw text for general expressions (generics, M4).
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

// Like parse_range_bound, also recognizing '<name>'length [+N|-N]' (e.g. 'd'length-1): sets
// `attribute_base` with `name` empty, resolved once lowering knows the real width
// (lower_function_specialization). Stops before the apostrophe, so nothing to rewind.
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

namespace
{

// The simple bound shapes lowering treats specially: 'N', 'name [+|- N]' and
// '<name>'length [+|- N]'.
struct simple_bound {
    int offset = 0;
    std::string_view name;
    std::string_view attribute_base;
    int line = 0;
    int column = 0;
};

std::optional<simple_bound> as_simple_bound(const expr &e)
{
    if (e.kind == expr_kind::int_literal) {
        return simple_bound{parse_decimal_literal_value(e.text), {}, {}, 0, 0};
    }
    if (e.kind == expr_kind::name) {
        return simple_bound{0, e.text, {}, e.line, e.column};
    }
    if (e.kind == expr_kind::attribute && !e.a && case_insensitive_equal(e.callee, "length")) {
        return simple_bound{0, {}, e.text, e.line, e.column};
    }
    if (e.kind == expr_kind::binary && (e.bop == binary_op::add || e.bop == binary_op::sub) &&
        e.b->kind == expr_kind::int_literal && e.a->kind != expr_kind::binary) {
        std::optional<simple_bound> base = as_simple_bound(*e.a);
        if (base && (!base->name.empty() || !base->attribute_base.empty())) {
            int offset = parse_decimal_literal_value(e.b->text);
            base->offset = e.bop == binary_op::sub ? -offset : offset;
            return base;
        }
    }
    return std::nullopt;
}

} // namespace

// Consumes a parenthesized constraint. A '<bound> downto|to <bound>' one fills `out`'s range
// fields; anything else yields only the raw text.
std::string_view parser::parse_optional_constraint_text(subtype_indication &out)
{
    if (!check(token_kind::left_paren)) {
        return {};
    }
    token open = advance();
    token last = open;
    expr *first = parse_expression();
    if (check(token_kind::kw_downto) || check(token_kind::kw_to)) {
        bool ascending = check(token_kind::kw_to);
        advance();
        expr *second = parse_expression();
        if (check(token_kind::right_paren)) {
            last = advance();
            out.ascending = ascending;
            if (std::optional<simple_bound> high = as_simple_bound(*first)) {
                out.first_bound = high->offset;
                out.first_bound_name = high->name;
                out.first_bound_attribute_base = high->attribute_base;
                out.first_bound_line = high->line;
                out.first_bound_column = high->column;
            }
            // 'string(1 to <name>'length [+|-|*|/ N])' only pre-sizes a string.
            const expr *length = second;
            const expr *operand = nullptr;
            char op = '\0';
            if (second->kind == expr_kind::binary && second->b->kind == expr_kind::int_literal) {
                length = second->a;
                operand = second->b;
                op = second->bop == binary_op::add   ? '+'
                     : second->bop == binary_op::sub ? '-'
                     : second->bop == binary_op::mul ? '*'
                     : second->bop == binary_op::div ? '/'
                                                     : '\0';
            }
            if (length->kind == expr_kind::attribute && !length->a &&
                case_insensitive_equal(length->callee, "length") &&
                first->kind == expr_kind::int_literal) {
                out.string_length_base = length->text;
                out.string_length_op = op;
                out.string_length_operand =
                    operand ? parse_decimal_literal_value(operand->text) : 0;
                return combine_span(open, last).spelling;
            }
            if (std::optional<simple_bound> low = as_simple_bound(*second)) {
                out.second_bound = low->offset;
                out.second_bound_name = low->name;
                out.second_bound_line = low->line;
                out.second_bound_column = low->column;
            }
            out.has_constant_range = true;
            out.first_expr = first;
            out.second_expr = second;
            return combine_span(open, last).spelling;
        }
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

// A scalar type's unparenthesized 'range <low> to|downto <high>' constraint (e.g. 'natural range 0
// to 2') is skipped, never enforced, as integer/natural/positive are with no constraint. EOF is
// checked on every iteration, not only at depth 0, or an unbalanced ')' before EOF loops forever.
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

// A declaration's ':=' value; aggregates are ordinary primary expressions.
expr *parser::parse_initial_value() { return parse_expression(); }

// 'name [, name...] : type [:= default] ; ...', the inside of an entity's 'generic ( ... );'.
// `type` goes through parse_subtype_indication like a constant's, so 'integer'/'natural'/
// 'positive' parse with no extra code; lowering restricts the type to those three (M4 generics).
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
        expr *default_value = accept(token_kind::colon_eq) ? parse_initial_value() : nullptr;
        for (const token &name : names) {
            ports.push_back(port_decl{name.spelling, mode, type, default_value});
        }
        if (!accept(token_kind::semicolon)) {
            break;
        }
    }
    return ports;
}

// 'component' already seen (not consumed) by parse_architecture's dispatch: 'component <name>
// [is] [generic (...);] [port (...);] end component [<name>];'. Reuses parse_generic_clause and
// parse_port_clause, since a component's shape matches an entity's (component_decl).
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

// Enumeration ('type <name> is (<literal>, ...);') and array ('... is array (<bound> to|downto
// <bound>) of <element>;') types are supported. The array form is consumed through 'is', then
// its rest is parsed (see parse_range_bound). Records and other types are later M4 work.
void parser::parse_array_type_declaration(token name, std::vector<type_decl> &out)
{
    advance(); // 'array'
    expect(token_kind::left_paren, "'('");

    type_decl t;
    t.name = name.spelling;
    t.line = name.line;
    t.column = name.column;
    t.is_array = true;
    expr *first = parse_expression();
    if (accept(token_kind::kw_range)) {
        expect(token_kind::less, "'<'");
        expect(token_kind::greater, "'>'");
        t.unconstrained = true;
    } else if (check(token_kind::kw_downto) || check(token_kind::kw_to)) {
        t.ascending = check(token_kind::kw_to);
        advance();
        t.first_bound = first;
        t.second_bound = parse_expression();
    } else if (first->kind == expr_kind::name) {
        t.index_type_name = first->text;
    } else {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected '<bound> to|downto <bound>' in an array type's range");
        recover_to_semicolon();
        return;
    }
    expect(token_kind::right_paren, "')'");
    expect(token_kind::kw_of, "'of'");
    t.element_type = parse_subtype_indication();
    expect(token_kind::semicolon, "';'");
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
            // Malformed field: recover_to_semicolon() always consumes a token; expect() may not.
            // Requiring expect() here risked a zero-progress loop (a `make fuzz` OOM hang from an
            // unbounded diagnostics list, the M1 "missing begin" bug class).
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
    expr *default_value = nullptr;
    if (accept(token_kind::colon_eq)) {
        default_value = parse_initial_value();
    }
    expect(token_kind::semicolon, "';'");
    for (const token &name : names) {
        out.push_back(variable_decl{name.spelling, type, default_value});
    }
}

// 'shared' already seen (not consumed): 'shared variable <name> [, <name>...] : <type>
// [:= <default>];' (docs/CHECKLIST.md M4), in an architecture's declarative part. Parsed like a
// signal's declaration; its assignment needs no extra parsing (see shared_variable_decl).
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

// 'function' already seen (not consumed): 'function <name> (<params>) return <type> [is]
// <declarative part> begin <statements> end [function] [<name>];' in an architecture
// (docs/CHECKLIST.md M4's "subprograms"). Body reuses parse_sequential_statements.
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

// Expression grammar: logical > relational > additive > multiplying > unary ('not') > primary.
// Shift/rotate operators are unsupported here: numeric_std's shift/rotate functions are lowered
// instead (docs/CHECKLIST.md M3).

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
        // parse_name_or_call_or_attribute(). Representing it as a call node lets lowering handle
        // 'abs x' and 'abs(x)' alike (parens are transparent; see parse_primary_expression).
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
        return parse_parenthesized();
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

// '(e)', or an aggregate: '(v0, v1)', '(field => v, ..)', '(0 => v, others => w)'.
expr *parser::parse_parenthesized()
{
    token open = advance(); // '('
    std::vector<expr *> values;
    std::vector<expr *> choices;
    bool any_choice = false;
    bool all_names = true;
    do {
        expr *choice = nullptr;
        expr *value = nullptr;
        if (check(token_kind::kw_others)) {
            token others = advance();
            expect(token_kind::arrow, "'=>'");
            choice = arena_.make<expr>();
            choice->kind = expr_kind::others_choice;
            choice->line = others.line;
            choice->column = others.column;
            value = parse_expression();
        } else {
            value = parse_expression();
            if (accept(token_kind::arrow)) {
                choice = value;
                value = parse_expression();
            }
        }
        any_choice = any_choice || choice != nullptr;
        all_names = all_names && choice != nullptr && choice->kind == expr_kind::name;
        choices.push_back(choice);
        values.push_back(value);
    } while (accept(token_kind::comma));
    expect(token_kind::right_paren, "')'");

    if (values.size() == 1 && !any_choice) {
        return values[0];
    }
    auto *node = arena_.make<expr>();
    node->line = open.line;
    node->column = open.column;
    if (values.size() == 1 && choices[0]->kind == expr_kind::others_choice) {
        node->kind = expr_kind::others_fill;
        node->a = values[0];
        return node;
    }
    node->args = hb::common::make_array<expr *>(arena_, values);
    if (all_names) {
        node->kind = expr_kind::record_aggregate;
        std::vector<std::string_view> names;
        for (const expr *choice : choices) {
            names.push_back(choice->text);
        }
        node->field_names = hb::common::make_array<std::string_view>(arena_, names);
        return node;
    }
    node->kind = expr_kind::array_aggregate;
    if (any_choice) {
        node->choices = hb::common::make_array<expr *>(arena_, choices);
    }
    return node;
}

expr *parser::parse_name_or_call_or_attribute() { return parse_name_suffixes(parse_name_head()); }

// Any run of '.field', '(index)' and '(hi downto lo)' after a name's first part, as in
// 'ctrl.ir(2)', 'bus(i).addr(15 downto 0)' or 'mem(i)(3)'.
expr *parser::parse_name_suffixes(expr *prefix)
{
    while (true) {
        if (check(token_kind::dot)) {
            advance();
            token field = expect(token_kind::identifier, "a field name");
            auto *node = arena_.make<expr>();
            node->kind = expr_kind::field;
            node->line = prefix->line;
            node->column = prefix->column;
            node->a = prefix;
            node->text = field.spelling;
            prefix = node;
            continue;
        }
        if (check(token_kind::apostrophe) && prefix->kind == expr_kind::field) {
            advance();
            token attr = expect(token_kind::identifier, "an attribute name");
            auto *node = arena_.make<expr>();
            node->kind = expr_kind::attribute;
            node->line = prefix->line;
            node->column = prefix->column;
            node->a = prefix;
            node->callee = attr.spelling;
            return node;
        }
        if (!check(token_kind::left_paren) || prefix->kind == expr_kind::attribute) {
            return prefix;
        }
        advance();
        expr *first = parse_expression();
        auto *node = arena_.make<expr>();
        node->line = prefix->line;
        node->column = prefix->column;
        node->a = prefix;
        if (check(token_kind::kw_downto) || check(token_kind::kw_to)) {
            node->kind = expr_kind::slice_read;
            node->slice_ascending = check(token_kind::kw_to);
            advance();
            node->b = first;
            node->c = parse_expression();
        } else {
            node->kind = expr_kind::indexed;
            std::vector<expr *> args{first};
            node->args = hb::common::make_array<expr *>(arena_, args);
        }
        expect(token_kind::right_paren, "')'");
        prefix = node;
    }
}

void parser::parse_target_suffixes(const token &name, expr *&index, std::string_view &field,
                                   expr *&target_expr)
{
    auto *base = arena_.make<expr>();
    base->kind = expr_kind::name;
    base->line = name.line;
    base->column = name.column;
    base->text = name.spelling;
    expr *whole = parse_name_suffixes(base);
    if (whole == base) {
        return;
    }
    if (whole->a == base && whole->kind == expr_kind::indexed) {
        index = whole->args[0];
    } else if (whole->a == base && whole->kind == expr_kind::field) {
        field = whole->text;
    } else {
        target_expr = whole;
    }
}

// The name itself, with the first parenthesized group or attribute that may follow it.
expr *parser::parse_name_head()
{
    token name = advance();

    if (check(token_kind::left_paren)) {
        advance();
        if (!check(token_kind::right_paren)) {
            // Probe the first paren group: call/index ('name(i)') or slice ('name(hi downto lo)').
            // Only what follows decides it (downto/to vs ',' or ')').
            // downto/to are keywords, so parse_expression() stops before them: no rewind.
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
        if ((case_insensitive_equal(attr.spelling, "image") ||
             case_insensitive_equal(attr.spelling, "val") ||
             case_insensitive_equal(attr.spelling, "pos")) &&
            accept(token_kind::left_paren)) {
            node->b = parse_expression();
            expect(token_kind::right_paren, "')'");
        }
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
    expr *target_expr = nullptr;
    parse_target_suffixes(target, index, field, target_expr);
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
    s->target_expr = target_expr;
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
        case_choice choice;
        choice.line = current_.line;
        advance();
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

// Only "wait until <condition>;" is supported: the one idiom lowering accepts as an alternative to
// a sensitivity list for a clocked process (docs/PLAN.md section 3, `wait-process`). Unconditional,
// 'wait for' and 'wait on' are errors until needed.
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

// `t` is a string_literal token whose spelling includes the quotes; VHDL escapes an embedded quote
// by doubling it (""), the only escape this grammar has. Copies the unescaped text into arena
// storage, so the returned view stays valid (the arena owns it).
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

// The optional '[report <expr>] [severity <level>]' tail shared by 'assert' and 'report'. The
// severity is one of the four predefined names. Absent clauses keep their defaults.
void parser::parse_report_and_severity(std::string_view &message, bool &has_message, expr *&report,
                                       severity_level &severity)
{
    if (accept(token_kind::kw_report)) {
        token first = current_;
        expr *value = parse_expression();
        has_message = true;
        if (first.kind == token_kind::string_literal && value->kind == expr_kind::vector_literal &&
            value->text == first.spelling) {
            message = unescape_string_literal(first);
        } else {
            report = value;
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

// 'assert' already seen (not consumed): 'assert <condition> [report <string-literal>] [severity
// <level>];', a sequential statement (docs/CHECKLIST.md M4). The concurrent form is
// parse_concurrent_assert_statement.
stmt *parser::parse_assert_statement()
{
    token assert_tok = expect(token_kind::kw_assert, "'assert'");
    expr *condition = parse_expression();
    std::string_view message;
    bool has_message = false;
    expr *report = nullptr;
    severity_level severity = severity_level::error;
    parse_report_and_severity(message, has_message, report, severity);
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::assert_stmt;
    s->line = assert_tok.line;
    s->column = assert_tok.column;
    s->value = condition;
    s->assert_message = message;
    s->assert_has_message = has_message;
    s->assert_report = report;
    s->assert_severity = severity;
    return s;
}

// 'return' already seen (not consumed): 'return <expr>;', a function body's only way to produce its
// result (docs/CHECKLIST.md M4's "subprograms"). A bare 'return;' is only meaningful in a
// procedure, which is unsupported: a clear, recovering error.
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

// 'assert' already seen (not consumed) by parse_concurrent_statements: the same grammar as the
// sequential form above, as its own concurrent statement rather than inside a process
// (docs/CHECKLIST.md M4).
concurrent_assert parser::parse_concurrent_assert_statement()
{
    token assert_tok = expect(token_kind::kw_assert, "'assert'");
    expr *condition = parse_expression();
    std::string_view message;
    bool has_message = false;
    expr *report = nullptr;
    severity_level severity = severity_level::error;
    parse_report_and_severity(message, has_message, report, severity);
    expect(token_kind::semicolon, "';'");

    concurrent_assert a;
    a.condition = condition;
    a.assert_message = message;
    a.assert_has_message = has_message;
    a.assert_report = report;
    a.assert_severity = severity;
    a.line = assert_tok.line;
    a.column = assert_tok.column;
    return a;
}

stmt *parser::parse_if_statement()
{
    int if_line = current_.line;
    expect(token_kind::kw_if, "'if'");
    std::vector<if_branch> branches;

    if_branch first;
    first.line = if_line;
    first.condition = parse_expression();
    expect(token_kind::kw_then, "'then'");
    first.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
    branches.push_back(first);

    while (check(token_kind::kw_elsif)) {
        if_branch branch;
        branch.line = current_.line;
        advance();
        branch.condition = parse_expression();
        expect(token_kind::kw_then, "'then'");
        branch.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
        branches.push_back(branch);
    }
    int else_line = current_.line;
    if (accept(token_kind::kw_else)) {
        if_branch branch; // condition stays nullptr: this is the 'else'
        branch.line = else_line;
        branch.body = hb::common::make_array<stmt *>(arena_, parse_sequential_statements());
        branches.push_back(branch);
    }
    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_if, "'if'");
    expect(token_kind::semicolon, "';'");

    stmt *s = arena_.make<stmt>();
    s->kind = stmt_kind::if_stmt;
    s->line = if_line;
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
    if (check(token_kind::kw_report)) {
        // A bare 'report' is an assertion that always fails, at severity 'note' by default.
        auto *s = arena_.make<stmt>();
        s->kind = stmt_kind::assert_stmt;
        s->line = current_.line;
        s->column = current_.column;
        s->assert_severity = severity_level::note;
        parse_report_and_severity(s->assert_message, s->assert_has_message, s->assert_report,
                                  s->assert_severity);
        expect(token_kind::semicolon, "';'");
        s->value = arena_.make<expr>();
        s->value->line = s->line;
        s->value->column = s->column;
        s->value->text = "false";
        return s;
    }
    if (check(token_kind::kw_exit) || check(token_kind::kw_next)) {
        auto *s = arena_.make<stmt>();
        s->kind = check(token_kind::kw_exit) ? stmt_kind::exit_loop : stmt_kind::next_loop;
        token keyword = advance();
        s->line = keyword.line;
        s->column = keyword.column;
        if (accept(token_kind::kw_when)) {
            s->value = parse_expression();
        }
        expect(token_kind::semicolon, "';'");
        return s;
    }
    if (accept(token_kind::kw_null)) {
        expect(token_kind::semicolon, "';'");
        return nullptr; // does nothing, so there is nothing to keep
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
    // An item may name part of a signal ('ctrl.ir', 'irq(0)'); only the signal is recorded.
    do {
        token item = expect(token_kind::identifier, "a signal name");
        if (item.kind != token_kind::identifier) {
            break;
        }
        names.push_back(item.spelling);
        auto *name = arena_.make<expr>();
        name->kind = expr_kind::name;
        name->text = item.spelling;
        parse_name_suffixes(name);
    } while (accept(token_kind::comma));
    return names;
}

process_stmt parser::parse_process_statement()
{
    token keyword = expect(token_kind::kw_process, "'process'");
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
    result.line = keyword.line;
    result.column = keyword.column;
    result.sensitivity = hb::common::make_array<std::string_view>(arena_, sensitivity);
    result.locals = hb::common::make_array<variable_decl>(arena_, locals);
    result.body = hb::common::make_array<stmt *>(arena_, body);
    return result;
}

// 'when' already seen (not consumed) after `first_value`: parses the rest of a conditional
// signal assignment's waveform chain, 'when <cond> else <next>', recursively. Only valid in a
// concurrent assignment (processes use 'if'/'case'); only parse_concurrent_statements calls it.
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

// One item of a 'generic map ( ... )' or 'port map ( ... )' list: '<formal> => <actual>' or a
// bare '<actual>' (positional). A named formal is always a bare name here (partial association
// is unsupported). Both start by parsing one expression, since '=>' is not an operator.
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

// 'entity' already seen (not consumed) in parse_concurrent_statements: 'label : entity
// [<library>.]<name> [generic map (...)] [port map (...)];', the modern instantiation form that
// needs no component declaration (see instance_decl).
instance_decl parser::parse_instance_statement(token label)
{
    expect(token_kind::kw_entity, "'entity'");
    token name1 = expect(token_kind::identifier, "a library name");
    std::string_view entity_name = name1.spelling;
    if (accept(token_kind::dot)) {
        // name1 was a library prefix (e.g. 'work'), not the entity name. Every input is one flat
        // entity namespace regardless of library (docs/CHECKLIST.md's "dependency search"), so the
        // library name is accepted and ignored.
        token name2 = expect(token_kind::identifier, "an entity name after '.'");
        entity_name = name2.spelling;
    } else {
        // Checked against GHDL: a direct instantiation's name must be library-qualified.
        // (A component instantiation's name may be bare; see parse_concurrent_statements.)
        // Recovers by using the bare name as the entity name, so later errors are not masked.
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

// The 'component' keyword, if present, is already consumed by the caller: 'label : [component]
// <name> [generic map (...)] [port map (...)];', the historical form, checked against a
// component_decl in the same architecture rather than an entity (see instance_decl).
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

// Whether the current token starts a declaration a block or generate may hold.
bool parser::at_region_declaration() const
{
    return check(token_kind::kw_signal) || check(token_kind::kw_constant) ||
           check(token_kind::kw_type);
}

// The declarative part and statements of a block's or generate's body, up to its 'end'.
void parser::parse_region(concurrent_region &region, bool needs_begin)
{
    std::vector<constant_decl> constants;
    std::vector<signal_decl> signals;
    std::vector<type_decl> types;
    bool declared = false;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file) && (needs_begin || at_region_declaration())) {
        declared = true;
        if (check(token_kind::kw_signal)) {
            parse_signal_declaration(signals);
        } else if (check(token_kind::kw_constant)) {
            parse_constant_declaration(constants, /*require_value=*/true);
        } else if (check(token_kind::kw_type)) {
            parse_type_declaration(types);
        } else {
            diagnostics_.report(hb::common::severity::error,
                                {file_name_, current_.line, current_.column},
                                std::format("unsupported declaration {} (only constants, signals "
                                            "and types are supported in a block or generate)",
                                            describe(current_)));
            recover_to_semicolon();
        }
    }
    if (needs_begin || declared) {
        expect(token_kind::kw_begin, "'begin'");
    } else {
        accept(token_kind::kw_begin);
    }
    parse_concurrent_statements(region);
    region.constants = hb::common::make_array<constant_decl>(arena_, constants);
    region.types = hb::common::make_array<type_decl>(arena_, types);
    region.signals = hb::common::make_array<signal_decl>(arena_, signals);
}

// 'for' already seen (not consumed): 'label : for <var> in <bound> to|downto <bound> generate ...
// end generate [<label>];'. <bound> uses parse_range_bound's shape, as every other range in this
// parser does.
for_generate_decl parser::parse_for_generate_statement(token label)
{
    expect(token_kind::kw_for, "'for'");
    token var = expect(token_kind::identifier, "a loop variable name");
    expect(token_kind::kw_in, "'in'");

    expr *first = parse_expression();
    bool ascending = check(token_kind::kw_to);
    expr *second = nullptr;
    if (accept(token_kind::kw_to) || accept(token_kind::kw_downto)) {
        second = parse_expression();
    } else {
        diagnostics_.report(hb::common::severity::error,
                            {file_name_, current_.line, current_.column},
                            "expected '<bound> to|downto <bound>' in a for-generate's range");
    }
    expect(token_kind::kw_generate, "'generate'");

    concurrent_region body;
    parse_region(body, /*needs_begin=*/false);

    expect(token_kind::kw_end, "'end'");
    expect(token_kind::kw_generate, "'generate'");
    check_optional_end_label(label.spelling);
    expect(token_kind::semicolon, "';'");

    for_generate_decl decl;
    decl.label = label.spelling;
    decl.var_name = var.spelling;
    decl.ascending = ascending;
    decl.first_bound = first;
    decl.second_bound = second != nullptr ? second : first;
    decl.body = body;
    decl.line = label.line;
    decl.column = label.column;
    return decl;
}

// 'for' already seen (not consumed): 'for <var> in <bound> to|downto <bound> loop <statements>
// end loop;', the sequential form (inside a process or function; see stmt_kind::for_loop),
// unlike the concurrent one above. Unlabeled only, as NEORV32 and most real code write it.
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
        // Neither a literal nor a bare name (with optional offset), e.g. '(d'length/4)-1': a
        // general expression. parse_range_bound consumed nothing on this path, so starting fresh
        // here is safe.
        first_bound_expr = parse_expression();
        got_first = true;
    }

    // '<name>'range' (the whole loop range) or '<name>'length [+N|-N]' (one bound, checked below).
    // Checked here because parse_range_bound stops right before an apostrophe, leaving it for this
    // check with nothing to rewind.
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
        parse_region(branch.body, /*needs_begin=*/false);
        branches.push_back(branch);
        if (!accept(token_kind::kw_elsif)) {
            break;
        }
    }
    if (accept(token_kind::kw_else)) {
        expect(token_kind::kw_generate, "'generate'");
        if_generate_branch branch; // condition stays null: the final 'else'
        parse_region(branch.body, /*needs_begin=*/false);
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

    block_decl decl;
    parse_region(decl, /*needs_begin=*/true);

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_block);
    check_optional_end_label(label.spelling);
    expect(token_kind::semicolon, "';'");

    decl.label = label.spelling;
    decl.line = label.line;
    decl.column = label.column;
    return decl;
}

// 'with <selector> select <target> <= <value> when <choices>, ...;', rewritten as the equivalent
// conditional assignment. The choices are exhaustive, so the last value needs no condition.
void parser::parse_selected_assignment(std::vector<concurrent_assign> &assigns)
{
    expect(token_kind::kw_with, "'with'");
    expr *selector = parse_expression();
    expect(token_kind::kw_select, "'select'");
    token target = expect(token_kind::identifier, "a signal name");
    concurrent_assign ca;
    ca.target = target.spelling;
    ca.line = target.line;
    ca.column = target.column;
    parse_target_suffixes(target, ca.index, ca.field, ca.target_expr);
    expect(token_kind::less_eq, "'<='");

    auto binary = [this](binary_op op, expr *a, expr *b) {
        auto *node = arena_.make<expr>();
        node->kind = expr_kind::binary;
        node->bop = op;
        node->line = a->line;
        node->column = a->column;
        node->a = a;
        node->b = b;
        return node;
    };
    std::vector<std::pair<expr *, expr *>> arms; // condition (null for 'others'), value
    do {
        expr *value = parse_expression();
        expect(token_kind::kw_when, "'when'");
        expr *condition = nullptr;
        if (!accept(token_kind::kw_others)) {
            do {
                expr *equals = binary(binary_op::eq, selector, parse_expression());
                condition = condition ? binary(binary_op::logical_or, condition, equals) : equals;
            } while (accept(token_kind::bar));
        }
        arms.emplace_back(condition, value);
    } while (accept(token_kind::comma));
    expect(token_kind::semicolon, "';'");

    ca.value = arms.back().second;
    for (std::size_t i = arms.size() - 1; i-- > 0;) {
        auto *node = arena_.make<expr>();
        node->kind = expr_kind::cond;
        node->line = arms[i].second->line;
        node->column = arms[i].second->column;
        node->a = arms[i].first;
        node->b = arms[i].second;
        node->c = ca.value;
        ca.value = node;
    }
    assigns.push_back(ca);
}

void parser::parse_concurrent_statements(concurrent_region &region)
{
    std::vector<concurrent_assign> assigns;
    std::vector<process_stmt> processes;
    std::vector<instance_decl> instances;
    std::vector<block_decl> blocks;
    std::vector<for_generate_decl> for_generates;
    std::vector<if_generate_decl> if_generates;
    std::vector<concurrent_assert> asserts;
    // 'elsif'/'else' also end this region when they close an if-generate arm
    // (parse_if_generate_statement). Neither ever starts a concurrent statement, so stopping on
    // them is never a loss for other callers.
    while (!check(token_kind::kw_end) && !check(token_kind::kw_elsif) &&
           !check(token_kind::kw_else) && !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_process)) {
            processes.push_back(parse_process_statement());
            continue;
        }
        if (check(token_kind::kw_assert)) {
            // Never labeled (as with plain concurrent signal assignments, which are not labeled yet
            // either): real code rarely labels an assertion, and this keeps the grammar unambiguous
            // without extra lookahead.
            asserts.push_back(parse_concurrent_assert_statement());
            continue;
        }
        if (check(token_kind::kw_with)) {
            parse_selected_assignment(assigns);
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
                } else if (check(token_kind::kw_assert)) {
                    asserts.push_back(parse_concurrent_assert_statement());
                } else if (check(token_kind::kw_with)) {
                    parse_selected_assignment(assigns);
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
                    // No distinguishing keyword: the 'component' keyword may be omitted entirely,
                    // and no other concurrent form here can start with a bare name (procedure calls
                    // are unsupported), so this is unambiguous.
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
            expr *target_expr = nullptr;
            parse_target_suffixes(first, index, field, target_expr);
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
            ca.target_expr = target_expr;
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
    region.assigns = hb::common::make_array<concurrent_assign>(arena_, assigns);
    region.processes = hb::common::make_array<process_stmt>(arena_, processes);
    region.instances = hb::common::make_array<instance_decl>(arena_, instances);
    region.blocks = hb::common::make_array<block_decl>(arena_, blocks);
    region.for_generates = hb::common::make_array<for_generate_decl>(arena_, for_generates);
    region.if_generates = hb::common::make_array<if_generate_decl>(arena_, if_generates);
    region.asserts = hb::common::make_array<concurrent_assert>(arena_, asserts);
}

// A context clause: 'library <name>[, <name>]*;' (recorded nowhere) and 'use <name>.<rest...>;'
// items, applying to the one unit that immediately follows (VHDL's scoping rule). ieee/std uses
// are built in and not recorded; any other name is a user package, by its second dotted part.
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

    std::vector<constant_decl> constants;
    std::vector<signal_decl> signals;
    std::vector<type_decl> types;
    std::vector<component_decl> components;
    std::vector<shared_variable_decl> shared_variables;
    std::vector<function_decl> functions;
    while (!check(token_kind::kw_begin) && !check(token_kind::kw_end) &&
           !check(token_kind::end_of_file)) {
        if (check(token_kind::kw_signal)) {
            parse_signal_declaration(signals);
        } else if (check(token_kind::kw_constant)) {
            parse_constant_declaration(constants, /*require_value=*/true);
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
                std::format("unsupported declaration {} (only constants, signals, "
                            "enumeration/array types, component declarations, shared "
                            "variables and functions are supported until later milestones)",
                            describe(current_)));
            recover_to_semicolon();
        }
    }
    expect(token_kind::kw_begin, "'begin'");

    auto *decl = arena_.make<architecture_decl>();
    parse_concurrent_statements(*decl);

    expect(token_kind::kw_end, "'end'");
    accept(token_kind::kw_architecture);
    check_optional_end_label(name.spelling);
    expect(token_kind::semicolon, "';'");

    decl->name = name.spelling;
    decl->line = name.line;
    decl->column = name.column;
    decl->entity_name = entity_name.spelling;
    decl->constants = hb::common::make_array<constant_decl>(arena_, constants);
    decl->types = hb::common::make_array<type_decl>(arena_, types);
    decl->components = hb::common::make_array<component_decl>(arena_, components);
    decl->signals = hb::common::make_array<signal_decl>(arena_, signals);
    decl->shared_variables = hb::common::make_array<shared_variable_decl>(arena_, shared_variables);
    decl->functions = hb::common::make_array<function_decl>(arena_, functions);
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
