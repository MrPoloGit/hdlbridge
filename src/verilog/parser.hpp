// parser.hpp - recursive-descent parser for the synthesizable part of Verilog-2005.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "verilog/ast.hpp"
#include "verilog/lexer.hpp"

namespace hb::verilog
{

// Parses a whole token stream. A construct that isn't supported is an error and is skipped, so
// the modules returned must not be converted if anything was reported.
class parser
{
  public:
    // `tokens` must end with an END token.
    parser(const std::vector<token> &tokens, hb::common::arena &arena,
           hb::common::diagnostic_engine &diagnostics);

    std::vector<module_decl *> parse_source();
    // The whole stream as one expression, as '-G' gives it; nullptr after an error.
    expr *parse_value();

  private:
    const token &peek(std::size_t ahead = 0) const;
    const token &next();
    bool at(std::string_view text, std::size_t ahead = 0) const; // a keyword or punctuation
    bool accept(std::string_view text);
    bool expect(std::string_view text);
    std::string_view expect_name();
    location here() const;
    void error(std::string message);
    void skip_statement();

    module_decl *parse_module();
    void parse_header_parameters(std::vector<item> &items);
    void parse_port_list(std::vector<item> &items, std::vector<std::string_view> &order);
    void parse_item(std::vector<item> &items);
    bool parse_unsupported_item();
    void parse_declaration(std::vector<item> &items);
    decl parse_declaration_prefix();
    void parse_parameters(std::vector<item> &items, bool is_local, bool in_header);
    void parse_continuous_assign(std::vector<item> &items);
    void parse_always(std::vector<item> &items);
    void declare_locals(std::vector<item> &items);
    void parse_instances(std::vector<item> &items);
    // parse_generate.cpp: generate constructs, functions and tasks.
    bool parse_generate_item(std::vector<item> &items);
    void parse_case_generate(std::vector<item> &items);
    generate_block *parse_generate_block();
    void parse_routine(std::vector<item> &items);
    void parse_routine_ports(std::vector<decl *> &ports);
    void parse_routine_declaration(std::vector<decl *> &ports, std::vector<decl *> &locals);
    std::span<connection> parse_connections();
    range parse_range();

    stmt *parse_statement();
    stmt *parse_block();
    void parse_block_declaration(std::vector<decl *> &locals);
    void hoist_locals(stmt &block, std::vector<decl *> &locals);
    std::string_view hoisted_name(std::string_view block, std::string_view local);
    stmt *parse_if();
    stmt *parse_case(case_kind matching);
    stmt *parse_assignment();
    stmt *parse_for();
    stmt *parse_while(stmt_kind kind);
    stmt *parse_loop_assignment();
    stmt *parse_system_task();

    expr *parse_expression();
    expr *parse_binary(int min_precedence);
    expr *parse_unary();
    expr *parse_primary();
    expr *parse_name();
    expr *parse_string();
    expr *parse_concatenation();
    expr *parse_number();
    expr *parse_lvalue();
    expr *make(expr_kind kind, location loc, std::string_view text = {}, expr *a = nullptr,
               expr *b = nullptr, expr *c = nullptr);

    const std::vector<token> &tokens_;
    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::size_t pos_ = 0;
    bool has_no_implicit_nets_ = false;
    int depth_ = 0;                    // of nested expressions and statements
    std::vector<decl *> block_locals_; // waiting for the item or routine that holds them
    std::set<std::string> names_;      // every identifier, lower-case, once one is made up
};

} // namespace hb::verilog
