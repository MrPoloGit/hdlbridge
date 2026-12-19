// parser.hpp - recursive-descent parser for the synthesizable part of Verilog and SystemVerilog.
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
    // The SystemVerilog packages met by parse_source, in order.
    const std::vector<package_decl *> &packages() const { return packages_; }
    // The whole stream as one expression, as '-G' gives it; nullptr after an error.
    expr *parse_value();

  private:
    const token &peek(std::size_t ahead = 0) const;
    const token &next();
    bool at(std::string_view text, std::size_t ahead = 0) const; // a keyword or punctuation
    bool accept(std::string_view text);
    bool expect(std::string_view text);
    std::string_view expect_name();
    void check_name(const token &t); // refuses an SV reserved word used as a name
    location here() const;
    void error(std::string message);
    void skip_statement();

    bool is_sv() const { return peek().is_sv; }
    void accept_label(); // SV's ': name' after 'end' and its kin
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
    stmt *parse_sv_body(std::string_view closing, std::vector<decl *> &ports,
                        std::vector<decl *> &locals);
    void parse_routine_ports(std::vector<decl *> &ports);
    void parse_routine_declaration(std::vector<decl *> &ports, std::vector<decl *> &locals);
    std::span<connection> parse_connections();
    range parse_range();

    // parse_sv.cpp: packages, types and declarations.
    package_decl *parse_package();
    void parse_import(std::vector<item> &items);
    void parse_typedef(std::vector<item> &items);
    bool parse_sv_item(std::vector<item> &items);
    bool at_data_type() const; // a declaration starts here
    // A typedef's name, followed by what is declared. Before '(' that would be an instance,
    // except where only a declaration can stand.
    bool at_named_type(bool can_be_instance = true) const;
    type_ref *parse_type(bool can_be_instance = true);
    void parse_struct(type_ref &type);
    void parse_enum(type_ref &type);
    range parse_dimension();
    expr *make_number(long long value, location loc);
    decl parse_sv_prefix();
    void parse_sv_declaration(std::vector<item> &items);
    // 'starts' takes the assignments of starting values; without it they are refused.
    void parse_sv_locals(std::vector<decl *> &locals, std::vector<stmt *> *starts = nullptr);
    void skip_assertion();
    expr *parse_pattern();
    expr *parse_inside(expr *value);
    stmt *parse_sv_statement(); // null if what follows is not SystemVerilog's own
    stmt *parse_update(expr *target, location loc);
    stmt *parse_prefix_step(); // '++i' and '--i'; null at anything else
    stmt *make_update(expr *target, location loc, std::string_view op, location where,
                      expr *amount);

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
    expr *parse_operand();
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
    std::size_t refused_names_ = 0;
    std::size_t pos_ = 0;
    bool has_no_implicit_nets_ = false;
    int depth_ = 0;                    // of nested expressions and statements
    std::vector<decl *> block_locals_; // waiting for the item or routine that holds them
    std::vector<package_decl *> packages_;
    std::set<std::string> names_; // every identifier, lower-case, once one is made up
};

} // namespace hb::verilog
