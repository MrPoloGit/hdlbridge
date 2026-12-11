// test_parser.cpp - behavior: parsing entities, architectures, ports and
// signals, and recovering from unsupported or malformed input.
// SPDX-License-Identifier: Apache-2.0
#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "testing.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/parser.hpp"

using hb::common::arena;
using hb::common::diagnostic_engine;
using hb::vhdl::binary_op;
using hb::vhdl::design_file;
using hb::vhdl::expr;
using hb::vhdl::expr_kind;
using hb::vhdl::lexer;
using hb::vhdl::parser;
using hb::vhdl::port_mode;
using hb::vhdl::severity_level;
using hb::vhdl::stmt_kind;
using hb::vhdl::unary_op;

namespace
{

design_file parse(std::string_view text, arena &a, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    return p.parse_design_file();
}

} // namespace

HB_TEST(parser_parses_entity_with_ports)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_entity_with_ports.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities.size() == 1);
    HB_EXPECT(file.entities[0]->name == "counter");
    HB_EXPECT(file.entities[0]->ports.size() == 2);
    HB_EXPECT(file.entities[0]->ports[0].name == "clk");
    HB_EXPECT(file.entities[0]->ports[0].mode == port_mode::in_mode);
    HB_EXPECT(file.entities[0]->ports[0].type.name == "std_logic");
    HB_EXPECT(file.entities[0]->ports[1].name == "count");
    HB_EXPECT(file.entities[0]->ports[1].mode == port_mode::out_mode);
    HB_EXPECT(file.entities[0]->ports[1].type.name == "std_logic_vector");
    HB_EXPECT(file.entities[0]->ports[1].type.constraint_text == "(3 downto 0)");
}

HB_TEST(parser_expands_shared_mode_and_type_across_names)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_expands_shared_mode_and_type_across_names.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities[0]->ports.size() == 3);
    HB_EXPECT(file.entities[0]->ports[2].name == "c");
    HB_EXPECT(file.entities[0]->ports[2].mode == port_mode::in_mode);
}

HB_TEST(parser_parses_process_with_if_elsif_else_and_signal_assignments)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_process_with_if_elsif_else_and_signal_assignments.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures.size() == 1);
    const hb::vhdl::architecture_decl &arch = *file.architectures[0];
    HB_EXPECT(arch.name == "rtl");
    HB_EXPECT(arch.entity_name == "e");
    HB_EXPECT(arch.signals.size() == 1);
    HB_EXPECT(arch.signals[0].name == "count_i");
    HB_EXPECT(arch.processes.size() == 1);
    HB_EXPECT(arch.processes[0].sensitivity.size() == 1);
    HB_EXPECT(arch.processes[0].sensitivity[0] == "clk");
    HB_EXPECT(arch.processes[0].body.size() == 1);

    const hb::vhdl::stmt &if_stmt = *arch.processes[0].body[0];
    HB_EXPECT(if_stmt.kind == stmt_kind::if_stmt);
    HB_EXPECT(if_stmt.branches.size() == 2); // 'if' and 'elsif'; no trailing 'else'

    const hb::vhdl::stmt &reset_assign = *if_stmt.branches[0].body[0];
    HB_EXPECT(reset_assign.kind == stmt_kind::assign);
    HB_EXPECT(reset_assign.target == "count_i");
    HB_EXPECT(reset_assign.value->kind == expr_kind::others_fill);

    const hb::vhdl::expr &clock_cond = *if_stmt.branches[1].condition;
    HB_EXPECT(clock_cond.kind == expr_kind::call);
    HB_EXPECT(clock_cond.callee == "rising_edge");
    HB_EXPECT(clock_cond.args.size() == 1);

    const hb::vhdl::stmt &incr_assign = *if_stmt.branches[1].body[0];
    HB_EXPECT(incr_assign.value->kind == expr_kind::binary);
    HB_EXPECT(incr_assign.value->bop == binary_op::add);
}

HB_TEST(parser_parses_concurrent_signal_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_concurrent_signal_assignment.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns.size() == 1);
    HB_EXPECT(file.architectures[0]->assigns[0].target == "y");
    HB_EXPECT(file.architectures[0]->assigns[0].value->kind == expr_kind::binary);
    HB_EXPECT(file.architectures[0]->assigns[0].value->bop == binary_op::logical_or);
}

HB_TEST(parser_parses_labeled_process_and_concatenation)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_labeled_process_and_concatenation.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->processes.size() == 1);
    HB_EXPECT(file.architectures[0]->processes[0].sensitivity.size() == 2);
    const hb::vhdl::stmt &assign = *file.architectures[0]->processes[0].body[0];
    HB_EXPECT(assign.value->bop == binary_op::concat);
}

HB_TEST(parser_reports_unsupported_statement_and_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_reports_unsupported_statement_and_recovers.vhd");
    // 'null' has no internal begin/end, so recover_to_semicolon() can
    // cleanly skip just that one statement and parsing resumes after it.
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors()); // the unsupported 'null' is an error
    HB_EXPECT(file.architectures[0]->assigns.size() == 2);
    HB_EXPECT(file.architectures[0]->assigns[0].target == "y");
    HB_EXPECT(file.architectures[0]->assigns[1].target == "z");
}

HB_TEST(parser_reports_mismatched_end_label)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_reports_mismatched_end_label.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_accepts_matching_end_label_case_insensitively)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_accepts_matching_end_label_case_insensitively.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
}

HB_TEST(parser_terminates_on_architecture_missing_begin)
{
    // Regression test: a fuzzer found that landing on 'end' while still
    // in the declarative part (missing/corrupted 'begin') made
    // recover_to_semicolon() a no-op, looping forever reporting the same
    // diagnostic. The declarative-part loop must also stop at 'end'.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_terminates_on_architecture_missing_begin.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors()); // missing 'begin' is reported
    HB_EXPECT(file.architectures.size() == 1);
}

HB_TEST(parser_reports_unsupported_architecture_declaration_and_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_reports_unsupported_architecture_declaration_and_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors()); // the unsupported 'constant' is an error
    HB_EXPECT(file.architectures.size() == 1);
    HB_EXPECT(file.architectures[0]->signals.size() == 1); // recovery kept parsing
    HB_EXPECT(file.architectures[0]->signals[0].name == "s");
}

HB_TEST(parser_reports_missing_semicolon)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_reports_missing_semicolon.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_parses_multiple_units_in_one_file)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_multiple_units_in_one_file.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities.size() == 2);
    HB_EXPECT(file.architectures.size() == 1);
}

HB_TEST(parser_parses_case_statement_with_multiple_choices_and_others)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_case_statement_with_multiple_choices_and_others.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::stmt &s = *file.architectures[0]->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::case_stmt);
    HB_EXPECT(s.cases.size() == 3);
    HB_EXPECT(s.cases[0].values.size() == 2);
    HB_EXPECT(s.cases[1].values.size() == 1);
    HB_EXPECT(s.cases[2].is_others);
}

HB_TEST(parser_parses_wait_until_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_wait_until_statement.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->processes[0].body[0]->kind == stmt_kind::wait_until);
}

HB_TEST(parser_rejects_unconditional_wait)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_rejects_unconditional_wait.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_parses_variable_declaration_and_variable_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_variable_declaration_and_variable_assignment.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::process_stmt &p = file.architectures[0]->processes[0];
    HB_EXPECT(p.locals.size() == 2);
    HB_EXPECT(p.locals[0].name == "count");
    HB_EXPECT(p.locals[1].name == "total");
    HB_EXPECT(p.body[0]->is_variable);
}

HB_TEST(parser_distinguishes_signal_from_variable_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_distinguishes_signal_from_variable_assignment.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(!file.architectures[0]->processes[0].body[0]->is_variable);
}

HB_TEST(parser_parses_a_shared_variable_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_shared_variable_declaration.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->shared_variables.size() == 1);
    HB_EXPECT(file.architectures[0]->shared_variables[0].name == "ram");
    HB_EXPECT(file.architectures[0]->shared_variables[0].type.name == "ram_t");
    HB_EXPECT(file.architectures[0]->shared_variables[0].default_value == nullptr);
}

HB_TEST(parser_parses_a_shared_variable_s_memory_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_shared_variable_s_memory_initial_value.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const expr *v = file.architectures[0]->shared_variables[0].default_value;
    HB_EXPECT(v != nullptr);
    HB_EXPECT(v->kind == expr_kind::others_fill);
}

HB_TEST(parser_parses_binary_vector_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_binary_vector_literal.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->kind == expr_kind::vector_literal);
    HB_EXPECT(file.architectures[0]->assigns[0].value->text == "\"0110\"");
}

HB_TEST(parser_parses_a_hex_bit_string_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_hex_bit_string_literal.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->kind == expr_kind::vector_literal);
    HB_EXPECT(file.architectures[0]->assigns[0].value->text == "\"11111111\"");
}

HB_TEST(parser_parses_an_octal_bit_string_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_octal_bit_string_literal.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->text == "\"111\"");
}

HB_TEST(parser_parses_a_signed_prefixed_bit_string_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_signed_prefixed_bit_string_literal.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->text == "\"00011111\"");
}

HB_TEST(parser_ignores_an_underscore_digit_separator_in_a_bit_string_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_ignores_an_underscore_digit_separator_in_a_bit_string_literal.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->text == "\"0000000011111111\"");
}

HB_TEST(parser_rejects_a_decimal_bit_string_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_a_decimal_bit_string_literal.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_rejects_a_bit_string_literal_with_an_invalid_digit_for_its_base)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_rejects_a_bit_string_literal_with_an_invalid_digit_for_its_base.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_parses_multiplying_operators_tighter_than_additive)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_multiplying_operators_tighter_than_additive.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Top-level operator is the *last* additive one: (a + (b*c)) - ((d/e mod f) rem g)
    const hb::vhdl::expr &top = *file.architectures[0]->assigns[0].value;
    HB_EXPECT(top.kind == expr_kind::binary);
    HB_EXPECT(top.bop == binary_op::sub);
    HB_EXPECT(top.a->bop == binary_op::add);
    HB_EXPECT(top.a->b->bop == binary_op::mul); // b * c
    HB_EXPECT(top.b->bop == binary_op::rem);
    HB_EXPECT(top.b->a->bop == binary_op::mod);
    HB_EXPECT(top.b->a->a->bop == binary_op::div); // d / e
}

HB_TEST(parser_parses_leading_unary_minus)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_leading_unary_minus.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::expr &top = *file.architectures[0]->assigns[0].value;
    HB_EXPECT(top.kind == expr_kind::binary);
    HB_EXPECT(top.bop == binary_op::add);
    HB_EXPECT(top.a->kind == expr_kind::unary);
    HB_EXPECT(top.a->uop == unary_op::negate);
    HB_EXPECT(top.a->a->text == "a");
}

HB_TEST(parser_treats_leading_unary_plus_as_a_no_op)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_treats_leading_unary_plus_as_a_no_op.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns[0].value->kind == expr_kind::name);
}

HB_TEST(parser_parses_abs_as_a_call_node_with_or_without_parens)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_abs_as_a_call_node_with_or_without_parens.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::expr &y1 = *file.architectures[0]->assigns[0].value;
    const hb::vhdl::expr &y2 = *file.architectures[0]->assigns[1].value;
    HB_EXPECT(y1.kind == expr_kind::call);
    HB_EXPECT(y1.callee == "abs");
    HB_EXPECT(y1.args.size() == 1);
    HB_EXPECT(y1.args[0]->text == "a");
    HB_EXPECT(y2.kind == expr_kind::call);
    HB_EXPECT(y2.callee == "abs");
    HB_EXPECT(y2.args[0]->text == "a");
}

HB_TEST(parser_parses_a_package_with_constants)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_package_with_constants.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.packages.size() == 1);
    HB_EXPECT(file.packages[0]->name == "my_pkg");
    HB_EXPECT(file.packages[0]->constants.size() == 3);
    HB_EXPECT(file.packages[0]->constants[0].name == "WIDTH");
    HB_EXPECT(file.packages[0]->constants[0].value != nullptr);
    HB_EXPECT(file.packages[0]->constants[1].name == "A");
    HB_EXPECT(file.packages[0]->constants[2].name == "B");
}

HB_TEST(parser_parses_a_deferred_constant_and_its_package_body)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_deferred_constant_and_its_package_body.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.packages.size() == 1);
    HB_EXPECT(file.packages[0]->constants[0].value == nullptr); // deferred
    HB_EXPECT(file.package_bodies.size() == 1);
    HB_EXPECT(file.package_bodies[0]->name == "my_pkg");
    HB_EXPECT(file.package_bodies[0]->constants[0].value != nullptr);
}

HB_TEST(parser_a_package_body_constant_needs_a_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_a_package_body_constant_needs_a_value.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_records_a_use_clause_on_the_entity_and_architecture_it_applies_to)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_records_a_use_clause_on_the_entity_and_architecture_it_applies_to.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities[0]->used_packages.size() == 1);
    HB_EXPECT(file.entities[0]->used_packages[0].package_name == "my_pkg");
    HB_EXPECT(file.architectures[0]->used_packages.size() == 1);
    HB_EXPECT(file.architectures[0]->used_packages[0].package_name == "other_pkg");
}

HB_TEST(parser_does_not_record_ieee_or_std_use_clauses_as_user_packages)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_does_not_record_ieee_or_std_use_clauses_as_user_packages.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities[0]->used_packages.empty());
}

HB_TEST(parser_parses_a_named_constant_range_bound_with_offset)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_named_constant_range_bound_with_offset.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &type = file.entities[0]->ports[0].type;
    HB_EXPECT(type.has_constant_range);
    HB_EXPECT(type.first_bound_name == "WIDTH");
    HB_EXPECT(type.first_bound == -1);
    HB_EXPECT(type.second_bound_name.empty());
    HB_EXPECT(type.second_bound == 0);
}

HB_TEST(parser_falls_back_to_raw_text_for_a_non_simple_range_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_falls_back_to_raw_text_for_a_non_simple_range_bound.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &type = file.entities[0]->ports[0].type;
    HB_EXPECT(!type.has_constant_range);
    HB_EXPECT(!type.constraint_text.empty());
}

HB_TEST(parser_parses_an_enumeration_type_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_enumeration_type_declaration.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->types.size() == 1);
    HB_EXPECT(file.architectures[0]->types[0].name == "state_t");
    HB_EXPECT(file.architectures[0]->types[0].literals.size() == 3);
    HB_EXPECT(file.architectures[0]->types[0].literals[0].name == "IDLE");
    HB_EXPECT(file.architectures[0]->types[0].literals[1].name == "RUN");
    HB_EXPECT(file.architectures[0]->types[0].literals[2].name == "DONE");
    HB_EXPECT(file.architectures[0]->signals[0].type.name == "state_t");
}

HB_TEST(parser_parses_a_conditional_signal_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_conditional_signal_assignment.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::expr &top = *file.architectures[0]->assigns[0].value;
    HB_EXPECT(top.kind == expr_kind::cond);
    HB_EXPECT(top.b->text == "a");             // first waveform
    HB_EXPECT(top.a->bop == binary_op::eq);    // 'sel = '1''
    HB_EXPECT(top.c->kind == expr_kind::cond); // the rest of the chain
    HB_EXPECT(top.c->b->text == "b");
    HB_EXPECT(top.c->c->text == "c"); // the final, when-less default
}

HB_TEST(parser_a_conditional_signal_assignment_needs_an_else)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_a_conditional_signal_assignment_needs_an_else.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_does_not_accept_when_else_in_a_sequential_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_does_not_accept_when_else_in_a_sequential_assignment.vhd");
    parse(vhdl_src, a, diagnostics);
    // VHDL only allows 'when ... else' on a *concurrent* signal
    // assignment; a sequential one inside a process must use 'if' or
    // 'case' instead, so this is a parse error, not a silently-accepted
    // extension.
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_parses_an_array_type_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_an_array_type_declaration.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->types.size() == 1);
    const auto &t = file.architectures[0]->types[0];
    HB_EXPECT(t.name == "ram_t");
    HB_EXPECT(t.is_array);
    HB_EXPECT(t.ascending);
    HB_EXPECT(t.first_bound == 0);
    HB_EXPECT(t.second_bound == 15);
    HB_EXPECT(t.element_type.name == "std_logic_vector");
    HB_EXPECT(file.architectures[0]->signals[0].type.name == "ram_t");
}

HB_TEST(parser_parses_a_memory_signal_s_positional_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_memory_signal_s_positional_initial_value.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const expr *v = file.architectures[0]->signals[0].default_value;
    HB_EXPECT(v != nullptr);
    HB_EXPECT(v->kind == expr_kind::array_aggregate);
    HB_EXPECT(v->args.size() == 4);
    HB_EXPECT(v->args[0]->text == "\"00000001\"");
}

HB_TEST(parser_parses_a_memory_signal_s_others_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_memory_signal_s_others_initial_value.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const expr *v = file.architectures[0]->signals[0].default_value;
    HB_EXPECT(v != nullptr);
    HB_EXPECT(v->kind == expr_kind::others_fill);
}

HB_TEST(parser_treats_a_single_parenthesized_default_as_plain_grouping)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_treats_a_single_parenthesized_default_as_plain_grouping.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const expr *v = file.architectures[0]->signals[0].default_value;
    HB_EXPECT(v != nullptr);
    HB_EXPECT(v->kind == expr_kind::bit_literal);
}

HB_TEST(parser_leaves_default_value_null_with_no_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_leaves_default_value_null_with_no_initial_value.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->signals[0].default_value == nullptr);
}

HB_TEST(parser_parses_a_downto_array_range_with_a_named_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_downto_array_range_with_a_named_bound.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &t = file.architectures[0]->types[0];
    HB_EXPECT(!t.ascending);
    HB_EXPECT(t.first_bound_name == "DEPTH");
    HB_EXPECT(t.first_bound == -1);
    HB_EXPECT(t.second_bound == 0);
}

HB_TEST(parser_parses_an_indexed_assignment_target_in_a_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_indexed_assignment_target_in_a_process.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::stmt &s = *file.architectures[0]->processes[0].body[0]->branches[0].body[0];
    HB_EXPECT(s.target == "mem");
    HB_EXPECT(s.index != nullptr);
    HB_EXPECT(s.index->text == "addr");
}

HB_TEST(parser_parses_an_indexed_concurrent_assignment_target)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_indexed_concurrent_assignment_target.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::concurrent_assign &ca = file.architectures[0]->assigns[0];
    HB_EXPECT(ca.target == "mem");
    HB_EXPECT(ca.index != nullptr);
    HB_EXPECT(ca.index->text == "addr");
}

HB_TEST(parser_parses_a_record_type_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_record_type_declaration.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &t = file.architectures[0]->types[0];
    HB_EXPECT(t.name == "bus_t");
    HB_EXPECT(t.is_record);
    HB_EXPECT(t.fields.size() == 2);
    HB_EXPECT(t.fields[0].name == "valid");
    HB_EXPECT(t.fields[0].type.name == "std_logic");
    HB_EXPECT(t.fields[1].name == "data");
    HB_EXPECT(t.fields[1].type.name == "std_logic_vector");
    HB_EXPECT(file.architectures[0]->signals[0].type.name == "bus_t");
}

HB_TEST(parser_parses_a_record_field_read)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_record_field_read.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::expr &value = *file.architectures[0]->assigns[0].value;
    HB_EXPECT(value.kind == expr_kind::field);
    HB_EXPECT(value.a->kind == expr_kind::name);
    HB_EXPECT(value.a->text == "ctrl");
    HB_EXPECT(value.text == "valid");
}

HB_TEST(parser_parses_a_record_field_assignment_target)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_record_field_assignment_target.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::concurrent_assign &ca = file.architectures[0]->assigns[0];
    HB_EXPECT(ca.target == "ctrl");
    HB_EXPECT(ca.field == "valid");
    HB_EXPECT(ca.index == nullptr);
}

HB_TEST(parser_parses_a_record_field_assignment_target_in_a_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_record_field_assignment_target_in_a_process.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::stmt &s = *file.architectures[0]->processes[0].body[0]->branches[0].body[0];
    HB_EXPECT(s.target == "ctrl");
    HB_EXPECT(s.field == "valid");
}

HB_TEST(parser_recovers_from_a_record_field_missing_a_semicolon)
{
    // Regression test: `make fuzz` found that a missing ';' after a
    // record field looped forever (zero token progress each iteration),
    // growing the diagnostics list without bound until out-of-memory --
    // the same bug class as M1's "architecture missing 'begin'" finding.
    // This must terminate (the real assertion here is that the test
    // process doesn't hang or get OOM-killed); it's fine for it to
    // report more errors along the way.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_recovers_from_a_record_field_missing_a_semicolon.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_recovers_from_a_port_default_with_unbalanced_parens)
{
    // Regression test: `make fuzz` found that a port's ':=' default with
    // more ')' than '(' drove skip_default_expression's depth negative,
    // so its depth==0-gated EOF check never fired -- an infinite loop,
    // same bug class as the record-field test above. Must terminate.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_recovers_from_a_port_default_with_unbalanced_parens.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(parser_parses_an_entity_generic_clause)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_an_entity_generic_clause.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &entity = *file.entities[0];
    HB_EXPECT(entity.generics.size() == 2);
    HB_EXPECT(entity.generics[0].name == "WIDTH");
    HB_EXPECT(entity.generics[0].type.name == "integer");
    HB_EXPECT(entity.generics[0].default_value != nullptr);
    HB_EXPECT(entity.generics[0].default_value->text == "8");
    HB_EXPECT(entity.generics[1].name == "DEPTH");
    HB_EXPECT(entity.generics[1].type.name == "natural");
    HB_EXPECT(entity.generics[1].default_value == nullptr);
    HB_EXPECT(entity.ports.size() == 1); // the generic clause didn't swallow the port clause
}

HB_TEST(parser_parses_multiple_generic_names_in_one_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_multiple_generic_names_in_one_declaration.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &entity = *file.entities[0];
    HB_EXPECT(entity.generics.size() == 2);
    HB_EXPECT(entity.generics[0].name == "A");
    HB_EXPECT(entity.generics[1].name == "B");
}

HB_TEST(parser_parses_an_entity_with_no_generic_clause)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_entity_with_no_generic_clause.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.entities[0]->generics.empty());
    HB_EXPECT(file.entities[0]->ports.size() == 1);
}

HB_TEST(parser_parses_a_direct_entity_instantiation_with_named_port_map)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_a_direct_entity_instantiation_with_named_port_map.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->instances.size() == 1);
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.label == "u1");
    HB_EXPECT(inst.entity_name == "sub"); // the 'work.' library prefix is dropped
    HB_EXPECT(inst.generic_map.empty());
    HB_EXPECT(inst.port_map.size() == 3);
    HB_EXPECT(inst.port_map[0].formal_name == "clk");
    HB_EXPECT(inst.port_map[0].actual->text == "clk");
    HB_EXPECT(inst.port_map[1].formal_name == "d");
    HB_EXPECT(inst.port_map[1].actual->text == "din");
    HB_EXPECT(!inst.port_map[0].is_open);
}

HB_TEST(parser_parses_a_direct_entity_instantiation_with_generic_and_port_maps)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_a_direct_entity_instantiation_with_generic_and_port_maps.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.entity_name == "sub");
    HB_EXPECT(inst.generic_map.size() == 1);
    HB_EXPECT(inst.generic_map[0].formal_name == "WIDTH");
    HB_EXPECT(inst.generic_map[0].actual->text == "16");
    HB_EXPECT(inst.port_map.size() == 4); // positional: formal_name left empty
    HB_EXPECT(inst.port_map[0].formal_name.empty());
    HB_EXPECT(inst.port_map[0].actual->text == "clk");
    HB_EXPECT(inst.port_map[3].actual->text == "q");
}

HB_TEST(parser_parses_an_open_port_in_a_port_map)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_an_open_port_in_a_port_map.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.port_map[1].formal_name == "q");
    HB_EXPECT(inst.port_map[1].is_open);
    HB_EXPECT(inst.port_map[1].actual == nullptr);
}

HB_TEST(parser_parses_a_bare_component_style_instantiation_with_no_entity_keyword)
{
    // A bare name (no 'entity'/'component' keyword at all) is the
    // historical component-instantiation form, which VHDL allows to
    // omit 'component' entirely -- unlike a direct entity instantiation,
    // whose 'entity' keyword is never optional. Whether a matching
    // 'component' declaration (and, through it, an entity) actually
    // exists is a lowering-level check, not a parse-level one; see
    // test_lower.cpp.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_a_bare_component_style_instantiation_with_no_entity_keyword.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->instances.size() == 1);
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.is_component);
    HB_EXPECT(inst.entity_name == "sub");
}

HB_TEST(parser_rejects_a_direct_entity_instantiation_with_no_library_prefix_but_recovers)
{
    // Checked directly against GHDL: 'entity sub' with no library
    // prefix is rejected ('entity name expected'), unlike the implicit-
    // component form, which has no 'entity' keyword at all and can be
    // bare. Recovers by still treating the bare name as the entity
    // name, so this doesn't mask the rest of the statement's own errors.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/"
        "parser_rejects_a_direct_entity_instantiation_with_no_library_prefix_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->instances.size() == 1);
    HB_EXPECT(file.architectures[0]->instances[0].entity_name == "sub");
    HB_EXPECT(file.architectures[0]->instances[0].port_map.size() == 1);
}

HB_TEST(parser_parses_an_explicit_architecture_selection)
{
    // Whether 'rtl' is actually a real, last-declared architecture of
    // 'sub' is a lowering-level check (see test_lower.cpp); the parser
    // only has to capture the name.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_explicit_architecture_selection.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->instances.size() == 1);
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.entity_name == "sub");
    HB_EXPECT(inst.architecture_name == "rtl");
    HB_EXPECT(inst.port_map.size() == 1);
}

HB_TEST(parser_leaves_architecture_name_empty_with_no_explicit_selection)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_leaves_architecture_name_empty_with_no_explicit_selection.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->instances[0].architecture_name.empty());
}

HB_TEST(parser_parses_a_component_declaration_and_instantiation)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_component_declaration_and_instantiation.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->components.size() == 1);
    const auto &comp = file.architectures[0]->components[0];
    HB_EXPECT(comp.name == "sub");
    HB_EXPECT(comp.generics.size() == 1);
    HB_EXPECT(comp.generics[0].name == "WIDTH");
    HB_EXPECT(comp.ports.size() == 2);
    HB_EXPECT(file.architectures[0]->instances.size() == 1);
    const auto &inst = file.architectures[0]->instances[0];
    HB_EXPECT(inst.is_component);
    HB_EXPECT(inst.entity_name == "sub");
    HB_EXPECT(inst.generic_map.size() == 1);
    HB_EXPECT(inst.port_map.size() == 2);
}

HB_TEST(parser_parses_a_plain_block_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_plain_block_statement.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->blocks.size() == 1);
    const auto &blk = file.architectures[0]->blocks[0];
    HB_EXPECT(blk.label == "b1");
    HB_EXPECT(blk.signals.size() == 1);
    HB_EXPECT(blk.assigns.size() == 2);
}

HB_TEST(parser_rejects_a_guarded_block_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_a_guarded_block_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->blocks.size() == 1);
    HB_EXPECT(file.architectures[0]->blocks[0].assigns.size() == 1);
    HB_EXPECT(file.architectures[0]->assigns.size() == 1); // recovery reached 'z <= s;' too
}

HB_TEST(parser_rejects_a_nested_block_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_a_nested_block_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->blocks.size() == 1);
}

HB_TEST(parser_parses_a_for_generate_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_parses_a_for_generate_statement.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->for_generates.size() == 1);
    const auto &gen = file.architectures[0]->for_generates[0];
    HB_EXPECT(gen.label == "gen1");
    HB_EXPECT(gen.var_name == "i");
    HB_EXPECT(gen.ascending);
    HB_EXPECT(gen.first_bound == 0);
    HB_EXPECT(gen.second_bound == 3);
    HB_EXPECT(gen.body.instances.size() == 1);
}

HB_TEST(parser_parses_a_downto_for_generate_with_a_named_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_downto_for_generate_with_a_named_bound.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const auto &gen = file.architectures[0]->for_generates[0];
    HB_EXPECT(!gen.ascending);
    HB_EXPECT(gen.first_bound_name == "DEPTH");
    HB_EXPECT(gen.first_bound == -1);
    HB_EXPECT(gen.second_bound == 0);
    HB_EXPECT(gen.body.assigns.size() == 1);
}

HB_TEST(parser_rejects_a_process_inside_a_for_generate_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_a_process_inside_a_for_generate_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->for_generates.size() == 1);
}

HB_TEST(parser_parses_an_if_elsif_else_generate_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_if_elsif_else_generate_statement.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->if_generates.size() == 1);
    const auto &gen = file.architectures[0]->if_generates[0];
    HB_EXPECT(gen.label == "gen1");
    HB_EXPECT(gen.branches.size() == 3);
    HB_EXPECT(gen.branches[0].condition != nullptr);
    HB_EXPECT(gen.branches[1].condition != nullptr);
    HB_EXPECT(gen.branches[2].condition == nullptr); // the final 'else'
    HB_EXPECT(gen.branches[0].body.assigns.size() == 1);
}

HB_TEST(parser_parses_an_if_generate_with_no_else)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_an_if_generate_with_no_else.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->if_generates[0].branches.size() == 1);
}

HB_TEST(parser_parses_a_sequential_assert_with_no_report_or_severity)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_a_sequential_assert_with_no_report_or_severity.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::stmt &s = *file.architectures[0]->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::assert_stmt);
    HB_EXPECT(!s.assert_has_message);
    HB_EXPECT(s.assert_severity == severity_level::error);
}

HB_TEST(parser_parses_a_sequential_assert_with_report_and_severity)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_sequential_assert_with_report_and_severity.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::vhdl::stmt &s = *file.architectures[0]->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::assert_stmt);
    HB_EXPECT(s.assert_has_message);
    HB_EXPECT(s.assert_message == "a must be high");
    HB_EXPECT(s.assert_severity == severity_level::warning);
}

HB_TEST(parser_unescapes_a_doubled_quote_in_a_report_string)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_unescapes_a_doubled_quote_in_a_report_string.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->processes[0].body[0]->assert_message == "say \"hi\"");
}

HB_TEST(parser_rejects_an_unknown_severity_level_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_an_unknown_severity_level_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns.size() == 1); // recovery didn't eat the rest
}

HB_TEST(parser_parses_a_concurrent_assert_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_concurrent_assert_statement.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->asserts.size() == 1);
    const auto &assertion = file.architectures[0]->asserts[0];
    HB_EXPECT(assertion.condition != nullptr);
    HB_EXPECT(assertion.assert_has_message);
    HB_EXPECT(assertion.assert_message == "a must be high");
    HB_EXPECT(assertion.assert_severity == severity_level::failure);
}

HB_TEST(parser_rejects_an_assert_statement_inside_a_for_generate_body_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_rejects_an_assert_statement_inside_a_for_generate_body_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->for_generates.size() == 1);
}

HB_TEST(parser_parses_a_function_declaration_with_params_and_a_local_variable)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "parser/parser_parses_a_function_declaration_with_params_and_a_local_variable.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->functions.size() == 1);
    const auto &fn = file.architectures[0]->functions[0];
    HB_EXPECT(fn.name == "my_max");
    HB_EXPECT(fn.params.size() == 2);
    HB_EXPECT(fn.params[0].name == "x");
    HB_EXPECT(fn.params[1].name == "y");
    HB_EXPECT(fn.return_type.name == "std_logic_vector");
    HB_EXPECT(fn.locals.size() == 1);
    HB_EXPECT(fn.locals[0].name == "r");
    HB_EXPECT(fn.body.size() == 2); // the 'if' and the 'return'
    HB_EXPECT(fn.body[1]->kind == stmt_kind::return_stmt);
}

HB_TEST(parser_parses_a_function_call_in_an_expression)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_parses_a_function_call_in_an_expression.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const expr *v = file.architectures[0]->assigns[0].value;
    HB_EXPECT(v->kind == expr_kind::call);
    HB_EXPECT(v->callee == "identity");
    HB_EXPECT(v->args.size() == 1);
}

HB_TEST(parser_rejects_a_bare_return_statement_but_recovers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("parser/parser_rejects_a_bare_return_statement_but_recovers.vhd");
    design_file file = parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(file.architectures[0]->assigns.size() == 1); // recovery didn't eat the rest
}

HB_TEST(parser_rejects_a_procedure_declaration)
{
    // Recovering cleanly past this one isn't promised: a 'procedure'
    // declaration has its own nested 'begin'/'end', which
    // recover_to_semicolon (deliberately stopping at a bare 'begin' or
    // 'end' too, for the common case of a bad declaration right before
    // the architecture's own 'begin') doesn't skip over -- a pre-
    // existing recovery limitation for any unsupported declaration
    // shaped this way, not specific to procedures.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("parser/parser_rejects_a_procedure_declaration.vhd");
    parse(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}
