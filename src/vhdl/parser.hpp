// parser.hpp - recursive-descent parser for the M1 VHDL subset.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "vhdl/ast.hpp"
#include "vhdl/lexer.hpp"

namespace hb::vhdl
{

// Parses entity declarations, architecture bodies, port clauses, signal
// declarations, concurrent signal assignments, process statements (with
// process-local variables), and the sequential statements ('if', 'case',
// 'wait until', signal and variable assignment) and expressions they need
// (docs/CHECKLIST.md M1 and M2). Every other declaration or statement
// kind is diagnosed as unsupported and skipped, with recovery, so later
// milestones' constructs produce a clear error today instead of being
// silently misread.
class parser
{
  public:
    parser(lexer &lex, hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
           std::string file_name);

    design_file parse_design_file();

  private:
    token advance();
    bool check(token_kind kind) const;
    bool accept(token_kind kind);
    token expect(token_kind kind, std::string_view what);
    static std::string_view describe(const token &t);
    static token combine_span(token first, token last);
    void recover_to_semicolon();
    void check_optional_end_label(std::string_view expected_name);

    std::vector<token> parse_identifier_list();
    subtype_indication parse_subtype_indication();
    std::string_view parse_optional_constraint_text(subtype_indication &out);
    void parse_optional_scalar_range(subtype_indication &out);
    bool parse_range_bound(int &value, std::string_view &name, int &name_line, int &name_column,
                           token &last);
    bool parse_range_bound_with_length(int &value, std::string_view &name,
                                       std::string_view &attribute_base, int &name_line,
                                       int &name_column, token &last);
    port_mode parse_optional_mode();
    void skip_default_expression();
    expr *parse_initial_value();

    std::vector<use_ref> parse_context_clause();
    entity_decl *parse_entity();
    architecture_decl *parse_architecture();
    package_decl *parse_package_decl_rest(); // 'package' already consumed
    package_body *parse_package_body_rest(); // 'package body' already consumed
    void parse_constant_declaration(std::vector<constant_decl> &out, bool require_value);
    std::vector<port_decl> parse_port_clause();
    void parse_generic_clause(std::vector<generic_decl> &out);
    void parse_signal_declaration(std::vector<signal_decl> &out);
    void parse_type_declaration(std::vector<type_decl> &out);
    void parse_array_type_declaration(token name, std::vector<type_decl> &out);
    void parse_record_type_declaration(token name, std::vector<type_decl> &out);
    void parse_variable_declaration(std::vector<variable_decl> &out);
    void parse_shared_variable_declaration(std::vector<shared_variable_decl> &out);
    function_decl parse_function_declaration();
    // A package declaration's own 'function <name> (<params>) return
    // <type>;' -- a prototype only, no body (the package_body supplies
    // one via parse_function_declaration, matched by name).
    function_decl parse_function_prototype();
    component_decl parse_component_declaration();

    expr *parse_conditional_waveform_rest(expr *first_value);
    void parse_concurrent_statements(std::vector<concurrent_assign> &assigns,
                                     std::vector<process_stmt> &processes,
                                     std::vector<instance_decl> &instances,
                                     std::vector<block_decl> &blocks,
                                     std::vector<for_generate_decl> &for_generates,
                                     std::vector<if_generate_decl> &if_generates,
                                     std::vector<concurrent_assert> &asserts);
    instance_decl parse_instance_statement(token label);
    instance_decl parse_component_instance_statement(token label);
    association_item parse_association_item();
    void parse_association_list(std::vector<association_item> &out);
    block_decl parse_block_statement(token label);
    for_generate_decl parse_for_generate_statement(token label);
    if_generate_decl parse_if_generate_statement(token label);
    generate_body parse_generate_body(std::string_view what);
    process_stmt parse_process_statement();
    std::vector<std::string_view> parse_sensitivity_list();
    std::vector<stmt *> parse_sequential_statements();
    stmt *parse_sequential_statement();
    stmt *parse_if_statement();
    stmt *parse_case_statement();
    stmt *parse_wait_statement();
    stmt *parse_assignment_statement();
    stmt *parse_assert_statement();
    stmt *parse_return_statement();
    stmt *parse_for_loop_statement();
    concurrent_assert parse_concurrent_assert_statement();
    void parse_report_and_severity(std::string_view &message, bool &has_message,
                                   severity_level &severity);
    std::string_view unescape_string_literal(token t);
    // Expands a based bit-string literal (e.g. 'X"FF"') into a plain
    // quoted binary one ('"11111111"'). Empty on an invalid digit or
    // an unsupported base ('D'), after reporting why.
    std::string_view decode_based_bit_string(token t);

    expr *parse_expression();
    expr *parse_logical_expression();
    expr *parse_relational_expression();
    expr *parse_additive_expression();
    expr *parse_multiplying_expression();
    expr *parse_unary_expression();
    expr *parse_power_expression();
    expr *parse_primary_expression();
    expr *parse_name_or_call_or_attribute();

    lexer &lexer_;
    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::string file_name_;
    token current_;
};

} // namespace hb::vhdl
