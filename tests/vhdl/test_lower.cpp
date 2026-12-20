// test_lower.cpp - behavior: lowering VHDL to IR, including name
// resolution, type checking and clocked-vs-combinational classification.
// SPDX-License-Identifier: Apache-2.0
#include <format>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "testing.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "vhdl/parser.hpp"

using hb::common::arena;
using hb::common::diagnostic_engine;
using hb::ir::binary_op;
using hb::ir::expr_kind;
using hb::ir::process_kind;
using hb::ir::severity_level;
using hb::ir::stmt_kind;
using hb::vhdl::lexer;
using hb::vhdl::parser;

namespace
{

hb::ir::module *parse_and_lower(std::string_view text, arena &a, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty()) {
        return nullptr;
    }
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
}

// Mirrors driver/main.cpp's own build_package_registry/merge_used_packages
// + lower() sequence, for one package and one entity+architecture in
// the same `text` (docs/CHECKLIST.md M4's "NEORV32 whole core").
hb::ir::module *parse_and_lower_with_package(std::string_view text, arena &a,
                                             diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty() || file.packages.empty()) {
        return nullptr;
    }
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    hb::vhdl::vector_constant_table vector_constants;
    const hb::vhdl::package_body *body =
        file.package_bodies.empty() ? nullptr : file.package_bodies[0];
    hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], body, constants,
                                     record_constants, vector_constants);
    std::vector<hb::vhdl::function_decl> functions(file.packages[0]->functions.begin(),
                                                   file.packages[0]->functions.end());
    if (body) {
        for (hb::vhdl::function_decl &proto : functions) {
            for (const hb::vhdl::function_decl &impl : body->functions) {
                if (proto.name == impl.name) {
                    proto.locals = impl.locals;
                    proto.body = impl.body;
                    break;
                }
            }
        }
    }
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                           constants, {}, {}, file.packages[0]->types, functions, record_constants,
                           file.packages[0]->components, vector_constants);
}

// Same as parse_and_lower_with_package, but also checked against
// `entities` -- for a package-declared component's own instantiation
// (docs/CHECKLIST.md M4's "NEORV32 whole core").
hb::ir::module *parse_and_lower_with_package_and_entities(std::string_view text,
                                                          const hb::vhdl::entity_registry &entities,
                                                          arena &a, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty() || file.packages.empty()) {
        return nullptr;
    }
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    hb::vhdl::vector_constant_table vector_constants;
    hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr, constants,
                                     record_constants, vector_constants);
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                           constants, entities, {}, file.packages[0]->types, {}, record_constants,
                           file.packages[0]->components, vector_constants);
}

hb::ir::module *parse_and_lower_with_constants(std::string_view text,
                                               const hb::vhdl::constant_table &constants, arena &a,
                                               diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty()) {
        return nullptr;
    }
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                           constants);
}

hb::ir::module *parse_and_lower_with_options(std::string_view text,
                                             const hb::vhdl::lower_options &options, arena &a,
                                             diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty()) {
        return nullptr;
    }
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                           {}, {}, options);
}

// Builds the entity_registry the design's instance statements are checked against
// (docs/CHECKLIST.md M4) from `text`'s entity and architecture declarations: an explicit
// architecture selection's validity depends on the latter (see entity_signature).
hb::vhdl::entity_registry build_registry(std::string_view text, arena &a,
                                         diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    std::vector<const hb::vhdl::entity_decl *> entities(file.entities.begin(), file.entities.end());
    std::vector<const hb::vhdl::architecture_decl *> architectures(file.architectures.begin(),
                                                                   file.architectures.end());
    return hb::vhdl::build_entity_registry(entities, architectures);
}

hb::ir::module *parse_and_lower_with_entities(std::string_view text,
                                              const hb::vhdl::entity_registry &entities, arena &a,
                                              diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty()) {
        return nullptr;
    }
    return hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                           {}, entities);
}

// The entity most instance-lowering tests instantiate: a clocked
// pass-through with one generic and three ports, registered under its
// own 'sub' key by build_registry's own lowercase-name convention.
const std::string kSubEntity = read_vhdl_snippet("lower/shared/sub_entity.vhd");

// Same entity as kSubEntity, with one architecture named 'rtl', for the
// explicit-architecture-selection tests: they need an architecture_registry entry to check the
// selection against (see entity_signature in lower.hpp).
const std::string kSubEntityWithArch = read_vhdl_snippet("lower/shared/sub_entity_with_arch.vhd");

// Same entity again, but with two architectures: 'behavioral', declared
// first, then 'rtl' -- only 'rtl' is the one this project's 'multi-arch:
// last' default ever actually converts.
const std::string kSubEntityWithTwoArchs =
    read_vhdl_snippet("lower/shared/sub_entity_with_two_archs.vhd");

} // namespace

HB_TEST(lower_builds_ports_and_signals_with_widths)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_ports_and_signals_with_widths.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->ports.size() == 2);
    HB_EXPECT(m->ports[0].kind.width == 1);
    HB_EXPECT(m->ports[1].kind.width == 4);
    HB_EXPECT(m->signals.size() == 1);
    HB_EXPECT(m->signals[0].kind.width == 8);
}

HB_TEST(lower_reports_undeclared_signal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_reports_undeclared_signal.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_reports_unsupported_type)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_reports_unsupported_type.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_reports_vector_type_without_constant_range)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_reports_vector_type_without_constant_range.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// HDLConvert audit case: a reversed range is a null (zero-element)
// range in real VHDL, not a mistake silently "fixed" via abs().
HB_TEST(lower_rejects_a_null_range_vector)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_a_null_range_vector.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_null_range_array_type)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_a_null_range_array_type.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_classifies_clocked_process_as_ff_and_drops_the_edge_check)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_classifies_clocked_process_as_ff_and_drops_the_edge_check.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.size() == 1);
    const hb::ir::process &proc = m->processes[0];
    HB_EXPECT(proc.kind == process_kind::FF);
    HB_EXPECT(proc.clock == "clk");
    HB_EXPECT(proc.edge == hb::ir::clock_edge::POS);
    HB_EXPECT(proc.body.size() == 1);
    HB_EXPECT(proc.body[0]->kind == stmt_kind::IF_STMT);
    // The clock check itself is dropped: the always_ff trigger already
    // means "this is a clock edge", so only the reset condition remains,
    // with the former clock branch's body as the implicit else.
    HB_EXPECT(proc.body[0]->branches.size() == 2);
    HB_EXPECT(proc.body[0]->branches[1].condition == nullptr);
}

HB_TEST(lower_classifies_process_without_clock_edge_as_comb)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_classifies_process_without_clock_edge_as_comb.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->processes[0].kind == process_kind::COMB);
}

// HDLConvert audit case: 'process(all)' (VHDL-2008) lowers as an
// ordinary combinational process -- lower_process's own clock-edge
// guard excludes sensitivity[0] == "all" from ff classification.
HB_TEST(lower_classifies_a_process_all_as_combinational)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_classifies_a_process_all_as_combinational.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.size() == 1);
    HB_EXPECT(m->processes[0].kind == process_kind::COMB);
}

// HDLConvert audit case: an attribute other than 'event (only
// understood inside a clock-edge condition) parses fine but is
// rejected with a clear error, never silently miscomputed.
HB_TEST(lower_rejects_a_general_attribute_outside_a_clock_edge_condition)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_a_general_attribute_outside_a_clock_edge_condition.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_requires_clock_edge_condition_to_be_the_last_branch)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_requires_clock_edge_condition_to_be_the_last_branch.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_maps_nine_value_literals_to_four_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_maps_nine_value_literals_to_four_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::BIT_CONST);
    HB_EXPECT(m->assigns[0].value->text == "1");
}

HB_TEST(lower_transparently_passes_through_unsigned_cast)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_transparently_passes_through_unsigned_cast.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::BINARY);
    HB_EXPECT(m->assigns[0].value->a->kind == expr_kind::NAME);
    HB_EXPECT(m->assigns[0].value->a->text == "a");
}

HB_TEST(lower_wraps_signed_cast_in_signed_cast_node)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_wraps_signed_cast_in_signed_cast_node.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // std_logic_vector(..) is still a transparent passthrough; signed(..)
    // is not (unlike unsigned(..), an undeclared-signed SV value already
    // behaves as unsigned, so $signed(..) is needed for real effect).
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::BINARY);
    HB_EXPECT(m->assigns[0].value->a->kind == expr_kind::SIGNED_CAST);
    HB_EXPECT(m->assigns[0].value->a->a->kind == expr_kind::NAME);
    HB_EXPECT(m->assigns[0].value->a->a->text == "a");
}

HB_TEST(lower_maps_vector_literal_to_bit_vector_const)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_maps_vector_literal_to_bit_vector_const.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::BIT_VECTOR_CONST);
    HB_EXPECT(m->assigns[0].value->text == "0110");
}

HB_TEST(lower_reports_invalid_vector_literal_character)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_reports_invalid_vector_literal_character.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_builds_case_statement)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_builds_case_statement.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::stmt &s = *m->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::CASE_STMT);
    HB_EXPECT(s.cases.size() == 2);
    HB_EXPECT(s.cases[0].values.size() == 2);
    HB_EXPECT(!s.cases[0].is_others);
    HB_EXPECT(s.cases[1].is_others);
}

HB_TEST(lower_recognizes_wait_until_as_a_clocked_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_recognizes_wait_until_as_a_clocked_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::process &proc = m->processes[0];
    HB_EXPECT(proc.kind == process_kind::FF);
    HB_EXPECT(proc.clock == "clk");
    HB_EXPECT(proc.edge == hb::ir::clock_edge::POS);
    HB_EXPECT(proc.body.size() == 1); // the 'wait until' itself is dropped
}

HB_TEST(lower_rejects_wait_with_an_unrecognized_condition)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_wait_with_an_unrecognized_condition.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_variable_always_uses_blocking_assignment_even_in_ff_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_variable_always_uses_blocking_assignment_even_in_ff_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::process &proc = m->processes[0];
    HB_EXPECT(proc.kind == process_kind::FF);
    const hb::ir::stmt &count_assign = *proc.body[0];
    HB_EXPECT(count_assign.kind == stmt_kind::ASSIGN);
    HB_EXPECT(count_assign.is_variable);
    const hb::ir::stmt &q_assign = *proc.body[1];
    HB_EXPECT(!q_assign.is_variable);
    // The variable is lifted to a module-scope declaration, like a signal.
    bool found = false;
    for (const hb::ir::signal &s : m->signals) {
        found = found || s.name == "count";
    }
    HB_EXPECT(found);
}

HB_TEST(lower_declares_a_shadowing_variable_inside_its_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_declares_a_shadowing_variable_inside_its_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals.size() == 1);
    HB_EXPECT(m->processes[0].locals.size() == 1);
}

HB_TEST(lower_inserts_read_after_write_shadow_for_a_comb_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_inserts_read_after_write_shadow_for_a_comb_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // A process of its own copies 's', ahead of the one that reads the copy.
    HB_EXPECT(m->processes.size() == 2);
    const hb::ir::process &copy = m->processes[0];
    const hb::ir::process &proc = m->processes[1];
    HB_EXPECT(copy.is_copy && proc.kind == process_kind::COMB);
    HB_EXPECT(copy.body.size() == 1 && proc.body.size() == 2);
    const hb::ir::stmt &snapshot = *copy.body[0];
    HB_EXPECT(snapshot.is_variable); // blocking: visible immediately
    HB_EXPECT(snapshot.value->kind == expr_kind::NAME);
    HB_EXPECT(snapshot.value->text == "s");
    // The body's read of 's' resolves to the shadow, not the real signal.
    const hb::ir::stmt &y_assign = *proc.body[1];
    HB_EXPECT(y_assign.target == "y");
    HB_EXPECT(y_assign.value->text == snapshot.target);
    HB_EXPECT(y_assign.value->text != "s");
    // Exactly one shadow signal was declared, beyond the real 's'.
    HB_EXPECT(m->signals.size() == 2);
}

HB_TEST(lower_does_not_shadow_a_signal_only_ever_written_in_a_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_does_not_shadow_a_signal_only_ever_written_in_a_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->processes[0].body.size() == 1); // no shadow snapshot inserted
    HB_EXPECT(m->signals.size() == 1);           // only 's' itself
}

HB_TEST(lower_maps_multiplying_and_rem_operators)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_maps_multiplying_and_rem_operators.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->bop == binary_op::MUL);
    HB_EXPECT(m->assigns[1].value->bop == binary_op::DIV);
    HB_EXPECT(m->assigns[2].value->bop == binary_op::REM);
}

HB_TEST(lower_builds_unary_negate_node)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_builds_unary_negate_node.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::UNARY);
    HB_EXPECT(m->assigns[0].value->uop == hb::ir::unary_op::NEGATE);
}

HB_TEST(lower_mod_builds_a_sign_aware_conditional_correction)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_mod_builds_a_sign_aware_conditional_correction.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Must be a conditional, not the unconditional "((a rem b) + b) rem b": that identity holds
    // only under infinite precision and overflows in fixed-width hardware when a and b share a sign
    // (see lower.cpp's lower_mod; tests/equiv/cases/arith has the formal proof).
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::COND);
    HB_EXPECT(result.b->bop == binary_op::ADD); // the "needs correction" branch: r + b
    HB_EXPECT(result.c->bop == binary_op::REM); // the "no correction needed" branch: r
}

HB_TEST(lower_resize_zero_extends_an_unsigned_name)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resize_zero_extends_an_unsigned_name.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::BINARY);
    HB_EXPECT(result.bop == binary_op::CONCAT);
    HB_EXPECT(result.a->kind == expr_kind::REPLICATE);
    HB_EXPECT(result.a->replicate_count == 4);
    HB_EXPECT(result.a->a->kind == expr_kind::BIT_CONST);
    HB_EXPECT(result.a->a->text == "0");
}

HB_TEST(lower_resize_sign_extends_a_signed_name)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_resize_sign_extends_a_signed_name.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::BINARY);
    HB_EXPECT(result.bop == binary_op::CONCAT);
    HB_EXPECT(result.a->kind == expr_kind::REPLICATE);
    HB_EXPECT(result.a->replicate_count == 4);
    HB_EXPECT(result.a->a->kind == expr_kind::SLICE); // the sign bit, replicated
    HB_EXPECT(result.a->a->slice_hi == 3);
    HB_EXPECT(result.a->a->slice_lo == 3);
}

HB_TEST(lower_resize_truncates_an_unsigned_name)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_resize_truncates_an_unsigned_name.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::SLICE);
    HB_EXPECT(result.slice_hi == 3);
    HB_EXPECT(result.slice_lo == 0);
}

HB_TEST(lower_resize_truncates_a_signed_name_keeping_the_original_sign_bit)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_resize_truncates_a_signed_name_keeping_the_original_sign_bit.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::BINARY);
    HB_EXPECT(result.bop == binary_op::CONCAT);
    HB_EXPECT(result.a->kind == expr_kind::SLICE); // the original sign bit
    HB_EXPECT(result.a->slice_hi == 7);
    HB_EXPECT(result.a->slice_lo == 7);
    HB_EXPECT(result.b->kind == expr_kind::SLICE); // the low new_width-1 bits
    HB_EXPECT(result.b->slice_hi == 2);
    HB_EXPECT(result.b->slice_lo == 0);
}

HB_TEST(lower_resize_requires_a_constant_width)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_resize_requires_a_constant_width.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_resize_requires_a_name_whose_width_is_known)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resize_requires_a_name_whose_width_is_known.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_shift_left_maps_to_shl_and_accepts_any_count_expression)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_shift_left_maps_to_shl_and_accepts_any_count_expression.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->bop == binary_op::SHL);
    HB_EXPECT(m->assigns[0].value->b->kind == expr_kind::INT_CONST);
}

HB_TEST(lower_shift_right_maps_to_shr_regardless_of_signedness)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_shift_right_maps_to_shr_regardless_of_signedness.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Both lower to the same IR op ('>>>'): SV itself only makes it an
    // arithmetic (sign-filling) shift when the operand is $signed(..).
    HB_EXPECT(m->assigns[0].value->bop == binary_op::SHR);
    HB_EXPECT(m->assigns[1].value->bop == binary_op::SHR);
    HB_EXPECT(m->assigns[1].value->a->kind == expr_kind::SIGNED_CAST);
}

HB_TEST(lower_rotate_left_builds_a_concat_of_two_slices)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rotate_left_builds_a_concat_of_two_slices.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::BINARY);
    HB_EXPECT(result.bop == binary_op::CONCAT);
    HB_EXPECT(result.a->kind == expr_kind::SLICE);
    HB_EXPECT(result.a->slice_hi == 4); // the low (8-3) bits move to the top
    HB_EXPECT(result.a->slice_lo == 0);
    HB_EXPECT(result.b->kind == expr_kind::SLICE);
    HB_EXPECT(result.b->slice_hi == 7); // the top 3 bits move to the bottom
    HB_EXPECT(result.b->slice_lo == 5);
}

HB_TEST(lower_rotate_by_zero_is_a_no_op)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rotate_by_zero_is_a_no_op.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::NAME);
    HB_EXPECT(m->assigns[0].value->text == "a");
}

HB_TEST(lower_builds_a_rotate_by_a_run_time_count)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_builds_a_rotate_by_a_run_time_count.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].value->kind == hb::ir::expr_kind::SIZE_CAST);
}

HB_TEST(lower_abs_builds_a_sign_bit_conditional)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_abs_builds_a_sign_bit_conditional.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::expr &result = *m->assigns[0].value;
    HB_EXPECT(result.kind == expr_kind::COND);
    HB_EXPECT(result.a->kind == expr_kind::SLICE);
    HB_EXPECT(result.a->slice_hi == 7);
    HB_EXPECT(result.a->slice_lo == 7);
    HB_EXPECT(result.b->kind == expr_kind::UNARY);
    HB_EXPECT(result.b->uop == hb::ir::unary_op::NEGATE);
}

HB_TEST(lower_abs_rejects_an_unsigned_argument)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_abs_rejects_an_unsigned_argument.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_resolves_a_named_constant_range_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::constant_table constants{{"width", 8}};
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_a_named_constant_range_bound.vhd");
    hb::ir::module *m = parse_and_lower_with_constants(vhdl_src, constants, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->ports[0].kind.width == 8);
}

HB_TEST(lower_reports_an_undeclared_name_used_as_a_range_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_reports_an_undeclared_name_used_as_a_range_bound.vhd");
    hb::ir::module *m = parse_and_lower_with_constants(vhdl_src, {}, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_resolves_a_bare_constant_name_in_an_expression)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::constant_table constants{{"max_count", 42}};
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_a_bare_constant_name_in_an_expression.vhd");
    hb::ir::module *m = parse_and_lower_with_constants(vhdl_src, constants, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // count = std_logic_vector(MAX_COUNT); the right-hand side of '=' is
    // the (transparent) std_logic_vector(..) cast around the resolved
    // constant.
    const hb::ir::expr &cmp = *m->processes[0].body[0]->branches[0].condition;
    HB_EXPECT(cmp.bop == binary_op::EQ);
    HB_EXPECT(cmp.b->kind == expr_kind::INT_CONST);
    HB_EXPECT(cmp.b->text == "42");
}

HB_TEST(fold_package_constants_folds_literals_and_arithmetic_over_earlier_constants)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant WIDTH : integer := 8;\n"
                        "  constant HALF : integer := WIDTH / 2;\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    HB_EXPECT(!diagnostics.has_errors());
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(ok);
    HB_EXPECT(table.at("width") == 8);
    HB_EXPECT(table.at("half") == 4);
}

HB_TEST(fold_package_constants_folds_a_math_real_address_width_idiom)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant DEPTH : integer := 100;\n"
                        "  constant ADDR_WIDTH : integer := integer(ceil(log2(real(DEPTH))));\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    HB_EXPECT(!diagnostics.has_errors());
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(ok);
    HB_EXPECT(table.at("depth") == 100);
    HB_EXPECT(table.at("addr_width") == 7); // ceil(log2(100)) = ceil(6.6439..) = 7
}

HB_TEST(fold_package_constants_folds_a_math_real_idiom_at_an_exact_power_of_two)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant DEPTH : integer := 8;\n"
                        "  constant ADDR_WIDTH : integer := integer(ceil(log2(real(DEPTH))));\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    HB_EXPECT(!diagnostics.has_errors());
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(ok);
    HB_EXPECT(table.at("addr_width") == 3); // log2(8) == 3.0 exactly, ceil is a no-op
}

HB_TEST(fold_package_constants_rejects_a_math_real_value_with_no_integer_wrapper)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant DEPTH : integer := 8;\n"
                        "  constant BOGUS : integer := ceil(log2(real(DEPTH)));\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    HB_EXPECT(!diagnostics.has_errors());
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(!ok); // a real value with no final 'integer(..)' cast doesn't fold
}

HB_TEST(lower_resolves_a_generic_default_computed_with_math_real)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_a_generic_default_computed_with_math_real.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->ports[0].kind.width == 7);
}

HB_TEST(fold_package_constants_resolves_a_deferred_constant_from_the_body)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant WIDTH : integer;\n"
                        "end package p;\n"
                        "package body p is\n"
                        "  constant WIDTH : integer := 16;\n"
                        "end package body p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    HB_EXPECT(!diagnostics.has_errors());
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok =
        hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0],
                                         file.package_bodies[0], table, records, vector_constants);
    HB_EXPECT(ok);
    HB_EXPECT(table.at("width") == 16);
}

HB_TEST(fold_package_constants_reports_a_deferred_constant_with_no_body)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant WIDTH : integer;\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    diagnostics = diagnostic_engine{}; // the decl itself is fine; reset before folding
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(!ok);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(fold_package_constants_reports_a_value_that_does_not_fold)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lexer lex("package p is\n"
                        "  constant WIDTH : integer := UNDECLARED_NAME;\n"
                        "end package p;\n",
                        "test.vhd", diagnostics);
    hb::vhdl::parser parser(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();
    diagnostics = diagnostic_engine{};
    hb::vhdl::constant_table table;
    hb::vhdl::record_constant_table records;
    hb::vhdl::vector_constant_table vector_constants;
    bool ok = hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], nullptr,
                                               table, records, vector_constants);
    HB_EXPECT(!ok);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(lower_builds_an_enum_typedef_with_a_minimal_width)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_enum_typedef_with_a_minimal_width.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->enum_types.size() == 1);
    HB_EXPECT(m->enum_types[0].name == "state_t");
    HB_EXPECT(m->enum_types[0].width == 2); // ceil(log2(3))
    HB_EXPECT(m->enum_types[0].literals.size() == 3);
    HB_EXPECT(m->enum_types[0].literals[0] == "IDLE");
    HB_EXPECT(m->enum_types[0].literals[1] == "RUN");
    HB_EXPECT(m->enum_types[0].literals[2] == "DONE");
    HB_EXPECT(m->signals[0].kind.enum_type_name == "state_t");
}

HB_TEST(lower_enum_width_is_one_bit_for_two_literals)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_enum_width_is_one_bit_for_two_literals.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->enum_types[0].width == 1);
}

HB_TEST(lower_resolves_an_enum_literal_used_as_a_case_choice_and_assigned_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_resolves_an_enum_literal_used_as_a_case_choice_and_assigned_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::stmt &case_stmt = *m->processes[0].body[0];
    HB_EXPECT(case_stmt.kind == stmt_kind::CASE_STMT);
    HB_EXPECT(case_stmt.cases[0].values[0]->kind == expr_kind::NAME);
    HB_EXPECT(case_stmt.cases[0].values[0]->text == "IDLE");
    HB_EXPECT(case_stmt.cases[0].body[0]->value->kind == expr_kind::NAME);
    HB_EXPECT(case_stmt.cases[0].body[0]->value->text == "RUN");
}

HB_TEST(lower_rejects_an_enum_literal_colliding_with_a_signal_name)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_enum_literal_colliding_with_a_signal_name.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_enum_typed_port)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_an_enum_typed_port.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_resize_of_an_enum_typed_name)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_resize_of_an_enum_typed_name.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_resolves_an_enum_literal_in_a_comparison)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_an_enum_literal_in_a_comparison.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::expr &cmp = *m->processes[0].body[0]->branches[0].condition;
    HB_EXPECT(cmp.bop == binary_op::EQ);
    HB_EXPECT(cmp.a->text == "state");
    HB_EXPECT(cmp.b->kind == expr_kind::NAME);
    HB_EXPECT(cmp.b->text == "RUN");
}

HB_TEST(lower_builds_a_cond_chain_for_a_conditional_signal_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_a_cond_chain_for_a_conditional_signal_assignment.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::expr &top = *m->assigns[0].value;
    HB_EXPECT(top.kind == expr_kind::COND);
    HB_EXPECT(top.b->text == "a");
    HB_EXPECT(top.c->kind == expr_kind::COND);
    HB_EXPECT(top.c->b->text == "b");
    HB_EXPECT(top.c->c->text == "c");
}

HB_TEST(lower_builds_an_array_signal_with_depth_and_element_type)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_array_signal_with_depth_and_element_type.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].kind.array_depth == 16);
    HB_EXPECT(m->signals[0].kind.width == 8);
    HB_EXPECT(!m->signals[0].kind.is_signed);
}

HB_TEST(lower_builds_a_memory_s_positional_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_memory_s_positional_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].init_values.size() == 4);
    HB_EXPECT(m->signals[0].init_values[0]->kind == expr_kind::BIT_VECTOR_CONST);
    HB_EXPECT(m->signals[0].init_values[0]->text == "00000001");
    HB_EXPECT(m->signals[0].init_values[3]->text == "00001000");
}

HB_TEST(lower_builds_a_memory_s_others_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_memory_s_others_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].init_values.size() == 4);
    for (hb::ir::expr *v : m->signals[0].init_values) {
        HB_EXPECT(v->text == "00000000");
    }
}

HB_TEST(lower_rejects_a_memory_initial_value_with_the_wrong_element_count)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_a_memory_initial_value_with_the_wrong_element_count.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_non_literal_memory_initial_value_element)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_non_literal_memory_initial_value_element.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_non_array_signal_s_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_non_array_signal_s_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_drops_a_signal_s_initial_value_when_asked_to)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.drop_init_values = true;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_non_array_signal_s_initial_value.vhd");
    lexer lex(vhdl_src, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    hb::ir::module *m = hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0],
                                        *file.architectures[0], {}, {}, options);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].init_values.empty());
}

HB_TEST(lower_rejects_an_output_port_s_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_output_port_s_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_warns_about_an_input_port_s_default)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_warns_about_an_input_port_s_default.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(m != nullptr);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(diagnostics.diagnostics().size() == 1);
    HB_EXPECT(diagnostics.diagnostics()[0].code == "PORTDEFAULT");
}

HB_TEST(lower_rejects_a_default_that_is_not_a_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_default_that_is_not_a_literal.vhd");
    lexer lex(vhdl_src, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    std::vector<const hb::vhdl::entity_decl *> decls(file.entities.begin(), file.entities.end());
    hb::vhdl::entity_registry entities = hb::vhdl::build_entity_registry(decls);
    hb::ir::module *m = hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[1],
                                        *file.architectures[1], {}, entities);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_declares_a_used_package_vector_constant_as_a_localparam)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_declares_a_used_package_vector_constant_as_a_localparam.vhd");
    hb::ir::module *m = parse_and_lower_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // Only the constants referred to, each once, dependencies first.
    HB_EXPECT(m->localparams.size() == 3);
    HB_EXPECT(m->localparams[0].name == "low_c");
    HB_EXPECT(m->localparams[1].name == "pair_c");
    HB_EXPECT(m->localparams[2].name == "mask_c");
}

HB_TEST(lower_rejects_assigning_to_a_package_constant)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_assigning_to_a_package_constant.vhd");
    hb::ir::module *m = parse_and_lower_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_warns_about_a_memory_s_initial_value_on_an_asic_target)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.asic_target = true;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_warns_about_a_memory_s_initial_value_on_an_asic_target.vhd");
    hb::ir::module *m = parse_and_lower_with_options(vhdl_src, options, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    bool found = false;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        found = found || (d.level == hb::common::severity::WARNING && d.code == "INITVAL");
    }
    HB_EXPECT(found);
}

HB_TEST(lower_does_not_warn_about_a_memory_s_initial_value_on_an_fpga_target)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.asic_target = false;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_does_not_warn_about_a_memory_s_initial_value_on_an_fpga_target.vhd");
    hb::ir::module *m = parse_and_lower_with_options(vhdl_src, options, a, diagnostics);
    HB_EXPECT(m != nullptr);
    HB_EXPECT(diagnostics.diagnostics().empty());
}

HB_TEST(lower_drops_a_memory_s_initial_value_when_asked_to)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.drop_init_values = true;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_drops_a_memory_s_initial_value_when_asked_to.vhd");
    hb::ir::module *m = parse_and_lower_with_options(vhdl_src, options, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].init_values.empty());
    HB_EXPECT(diagnostics.diagnostics().empty()); // nothing left to warn about either
}

HB_TEST(lower_builds_a_shared_variable_with_its_memory_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_shared_variable_with_its_memory_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals.size() == 1);
    HB_EXPECT(m->signals[0].name == "ram");
    HB_EXPECT(m->signals[0].kind.array_depth == 4);
    HB_EXPECT(m->signals[0].init_values.size() == 4);
    HB_EXPECT(m->signals[0].init_values[0]->text == "00000001");
}

HB_TEST(lower_a_shared_variable_s_write_uses_blocking_assignment_in_a_clocked_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_a_shared_variable_s_write_uses_blocking_assignment_in_a_clocked_process.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::stmt &s = *m->processes[0].body[0];
    HB_EXPECT(s.is_variable); // ':=' on a shared variable is always blocking, never '<='
    HB_EXPECT(s.target == "counter");
}

HB_TEST(lower_a_shared_variable_s_read_after_write_is_never_shadowed)
{
    // Unlike a signal, a variable's read always sees its own latest write immediately (no
    // read-after-write shadow). So a shared variable read right after its own write, in the same
    // combinational process, must resolve to its own name, never a shadow.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_a_shared_variable_s_read_after_write_is_never_shadowed.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::stmt &read_stmt = *m->processes[0].body[1];
    HB_EXPECT(read_stmt.value->kind == expr_kind::NAME);
    HB_EXPECT(read_stmt.value->text == "tmp"); // not a '__rw'-suffixed shadow name
}

HB_TEST(lower_builds_an_index_node_for_an_array_read)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_index_node_for_an_array_read.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::expr &value = *m->assigns[0].value;
    HB_EXPECT(value.kind == expr_kind::INDEX);
    HB_EXPECT(value.a->kind == expr_kind::NAME);
    HB_EXPECT(value.a->text == "mem");
    HB_EXPECT(value.b->text == "addr"); // to_integer(unsigned(..)) is transparent
}

HB_TEST(lower_builds_an_indexed_target_for_an_array_write)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_indexed_target_for_an_array_write.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].target == "mem");
    HB_EXPECT(m->assigns[0].index != nullptr);
    HB_EXPECT(m->assigns[0].index->text == "addr");
}

HB_TEST(lower_rejects_indexing_a_scalar_signal)
{
    // A std_logic_vector *can* be indexed -- VHDL's own single-bit
    // dynamic selection, see lower_builds_an_index_node_for_a_vector_bit_
    // select below -- but a plain, already-one-bit std_logic can't.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_indexing_a_scalar_signal.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_builds_an_index_node_for_a_vector_bit_select)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_index_node_for_a_vector_bit_select.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::INDEX);
    HB_EXPECT(m->assigns[0].value->a->text == "vec");
}

HB_TEST(lower_builds_an_indexed_target_for_a_vector_bit_select)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_indexed_target_for_a_vector_bit_select.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].index != nullptr);
    HB_EXPECT(m->assigns[0].target == "vec");
}

HB_TEST(lower_copies_a_whole_array)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_copies_a_whole_array.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns.size() == 1);
}

HB_TEST(lower_rejects_a_single_element_assigned_to_a_whole_array)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_single_element_assigned_to_a_whole_array.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_to_integer_rejects_a_plain_vector_with_no_sign_cast)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_to_integer_rejects_a_plain_vector_with_no_sign_cast.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_array_of_enum_elements_reuses_the_enum_typedef)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_array_of_enum_elements_reuses_the_enum_typedef.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].kind.array_depth == 4);
    HB_EXPECT(m->signals[0].kind.enum_type_name == "state_t");
}

HB_TEST(lower_builds_a_record_signal_with_field_types)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_record_signal_with_field_types.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->record_types.size() == 1);
    HB_EXPECT(m->record_types[0].name == "bus_t");
    HB_EXPECT(m->record_types[0].fields.size() == 2);
    HB_EXPECT(m->record_types[0].fields[0].name == "valid");
    HB_EXPECT(m->record_types[0].fields[0].kind.width == 1);
    HB_EXPECT(m->record_types[0].fields[1].name == "data");
    HB_EXPECT(m->record_types[0].fields[1].kind.width == 8);
    HB_EXPECT(m->signals[0].kind.record_type_name == "bus_t");
}

HB_TEST(lower_builds_a_field_node_for_a_record_read)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_field_node_for_a_record_read.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::expr &value = *m->assigns[0].value;
    HB_EXPECT(value.kind == expr_kind::FIELD);
    HB_EXPECT(value.a->kind == expr_kind::NAME);
    HB_EXPECT(value.a->text == "ctrl");
    HB_EXPECT(value.text == "data");
}

HB_TEST(lower_builds_a_field_target_for_a_record_write)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_field_target_for_a_record_write.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].target == "ctrl");
    HB_EXPECT(m->assigns[0].field == "data");
    HB_EXPECT(m->assigns[0].index == nullptr);
}

HB_TEST(lower_rejects_a_field_access_on_a_non_record)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_field_access_on_a_non_record.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_unknown_record_field)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_an_unknown_record_field.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_duplicate_field_name_in_one_record)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_duplicate_field_name_in_one_record.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_keeps_an_array_field_in_a_record)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_keeps_an_array_field_in_a_record.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->record_types[0].fields[0].kind.array_depth == 4);
}

HB_TEST(lower_rejects_a_record_typed_port)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_a_record_typed_port.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_an_array_of_records_is_allowed)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_an_array_of_records_is_allowed.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].kind.array_depth == 4);
    HB_EXPECT(m->signals[0].kind.record_type_name == "bus_t");
}

HB_TEST(lower_emits_a_generic_as_a_real_parameter_with_its_default)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_emits_a_generic_as_a_real_parameter_with_its_default.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generics.size() == 1);
    HB_EXPECT(m->generics[0].name == "WIDTH");
    HB_EXPECT(m->generics[0].default_value == "8");
}

HB_TEST(lower_sizes_a_port_from_a_generic_symbolically_not_a_folded_number)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_sizes_a_port_from_a_generic_symbolically_not_a_folded_number.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // The internal width is still a real number (resolved from the
    // default, for hdlbridge's own bookkeeping), but `width_expr` is what
    // the emitter actually prints -- see sv_emitter.cpp's type_suffix.
    HB_EXPECT(m->ports[0].kind.width == 8);
    HB_EXPECT(m->ports[0].kind.width_expr == "WIDTH-1");
}

HB_TEST(lower_sizes_a_signal_from_a_generic_with_no_offset)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_sizes_a_signal_from_a_generic_with_no_offset.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].kind.width == 9);
    HB_EXPECT(m->signals[0].kind.width_expr == "WIDTH");
}

HB_TEST(lower_resolves_a_plain_generic_reference_in_an_expression)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_a_plain_generic_reference_in_an_expression.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::expr &cond = *m->assigns[0].value->a;
    HB_EXPECT(cond.b->kind == expr_kind::NAME); // not folded to a literal number
    HB_EXPECT(cond.b->text == "WIDTH");
}

// Widths stay symbolic, so a generic needs no value until it has to decide what gets built.
HB_TEST(lower_keeps_a_generic_with_no_default_symbolic)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_generic_with_no_default_symbolic.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generics[0].default_value.empty());
    HB_EXPECT(m->ports[0].kind.width_expr == "WIDTH-1");
    HB_EXPECT(m->localparams[0].name == "half_c");
}

HB_TEST(lower_keeps_a_bit_generic_as_a_typed_parameter)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_bit_generic_as_a_typed_parameter.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generics[0].is_typed);
}

HB_TEST(lower_rejects_a_generic_name_colliding_with_a_signal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_generic_name_colliding_with_a_signal.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_a_later_generic_default_may_reference_an_earlier_one)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_a_later_generic_default_may_reference_an_earlier_one.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generics[1].default_value == "8");
}

HB_TEST(lower_rejects_resize_of_a_generic_width_operand)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_resize_of_a_generic_width_operand.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_keeps_a_generic_array_bound_symbolic)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_generic_array_bound_symbolic.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals[0].kind.array_depth == 4);
    HB_EXPECT(m->signals[0].kind.array_right_expr != nullptr);
}

HB_TEST(lower_builds_an_instance_with_a_named_port_and_generic_map)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_an_instance_with_a_named_port_and_generic_map.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances.size() == 1);
    const hb::ir::instance &inst = m->instances[0];
    HB_EXPECT(inst.label == "u1");
    HB_EXPECT(inst.module_name == "sub");
    HB_EXPECT(inst.generics.size() == 1);
    HB_EXPECT(inst.generics[0].name == "WIDTH");
    HB_EXPECT(inst.generics[0].actual->text == "16");
    HB_EXPECT(inst.ports.size() == 3);
    HB_EXPECT(inst.ports[0].name == "clk");
    HB_EXPECT(inst.ports[0].actual->text == "clk");
    HB_EXPECT(inst.ports[1].name == "d");
    HB_EXPECT(inst.ports[1].actual->text == "din");
    HB_EXPECT(inst.ports[2].name == "q");
    HB_EXPECT(inst.ports[2].actual->text == "dout");
}

HB_TEST(lower_resolves_a_positional_port_map_to_declared_names)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_resolves_a_positional_port_map_to_declared_names.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::instance &inst = m->instances[0];
    HB_EXPECT(inst.ports[0].name == "clk");
    HB_EXPECT(inst.ports[1].name == "d");
    HB_EXPECT(inst.ports[1].actual->text == "din");
    HB_EXPECT(inst.ports[2].name == "q");
    HB_EXPECT(inst.ports[2].actual->text == "dout");
}

HB_TEST(lower_supports_an_open_port)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet("lower/lower_supports_an_open_port.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances[0].ports[2].name == "q");
    HB_EXPECT(m->instances[0].ports[2].actual == nullptr);
}

HB_TEST(lower_builds_an_instance_with_an_explicit_architecture_selection)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntityWithArch, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_an_instance_with_an_explicit_architecture_selection.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances.size() == 1);
    HB_EXPECT(m->instances[0].module_name == "sub");
}

HB_TEST(lower_builds_an_instance_explicitly_selecting_the_last_of_several_architectures)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntityWithTwoArchs, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/"
        "lower_builds_an_instance_explicitly_selecting_the_last_of_several_architectures.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
}

HB_TEST(lower_rejects_an_explicit_architecture_selection_naming_an_unknown_architecture)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntityWithArch, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/"
        "lower_rejects_an_explicit_architecture_selection_naming_an_unknown_architecture.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_explicit_architecture_selection_of_an_entity_with_no_architecture)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/"
        "lower_rejects_an_explicit_architecture_selection_of_an_entity_with_no_architecture.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_explicit_architecture_selection_that_is_not_the_last_one)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntityWithTwoArchs, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_an_explicit_architecture_selection_that_is_not_the_last_one.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_omitting_a_generic_falls_back_to_its_default)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_omitting_a_generic_falls_back_to_its_default.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances[0].generics.empty()); // WIDTH falls back to sub's own default of 8
}

HB_TEST(lower_rejects_an_instantiation_of_an_undeclared_entity)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_an_instantiation_of_an_undeclared_entity.vhd"); // empty: 'sub' is not
                                                                             // declared anywhere
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_unknown_port_name_in_a_port_map)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_unknown_port_name_in_a_port_map.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_port_connected_more_than_once)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_port_connected_more_than_once.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_port_left_unconnected_and_unmentioned)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_port_left_unconnected_and_unmentioned.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_unknown_generic_name)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_an_unknown_generic_name.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_open_in_a_generic_map)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_open_in_a_generic_map.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_instance_label_colliding_with_a_signal)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_instance_label_colliding_with_a_signal.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_builds_a_component_instance_with_default_binding)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_component_instance_with_default_binding.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances.size() == 1);
    HB_EXPECT(m->instances[0].module_name == "sub");
    HB_EXPECT(m->instances[0].ports.size() == 3);
}

HB_TEST(lower_rejects_a_component_with_no_matching_entity_for_default_binding)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities;
    std::string vhdl_src =
        read_vhdl_snippet("lower/"
                          "lower_rejects_a_component_with_no_matching_entity_for_default_binding."
                          "vhd"); // empty: no 'sub' entity anywhere
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_an_instance_of_an_undeclared_component)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_instance_of_an_undeclared_component.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_duplicate_component_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_duplicate_component_declaration.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_builds_a_component_instance_from_a_package_declared_component)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_a_component_instance_from_a_package_declared_component.vhd");
    hb::ir::module *m =
        parse_and_lower_with_package_and_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances.size() == 1);
    HB_EXPECT(m->instances[0].module_name == "sub");
    HB_EXPECT(m->instances[0].ports.size() == 3);
}

HB_TEST(lower_inlines_a_block_s_signals_and_assigns)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_inlines_a_block_s_signals_and_assigns.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->signals.size() == 1);
    HB_EXPECT(m->signals[0].name == "s");
    HB_EXPECT(m->assigns.size() == 2);
}

HB_TEST(lower_inlines_a_block_s_own_enum_type)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_inlines_a_block_s_own_enum_type.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->enum_types.size() == 1);
    HB_EXPECT(m->enum_types[0].name == "state_t");
}

HB_TEST(lower_rejects_a_block_s_signal_colliding_with_the_architecture_s_own)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_a_block_s_signal_colliding_with_the_architecture_s_own.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_fully_unrolls_an_ascending_for_generate)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_fully_unrolls_an_ascending_for_generate.vhd");
    hb::ir::module *m = parse_and_lower_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->instances.size() == 3); // unrolled 0, 1, 2
    HB_EXPECT(m->instances[0].label == "gen1_0_u");
    HB_EXPECT(m->instances[1].label == "gen1_1_u");
    HB_EXPECT(m->instances[2].label == "gen1_2_u");
    HB_EXPECT(m->instances[0].ports[1].actual->b->text == "0"); // din[0]
    HB_EXPECT(m->instances[2].ports[1].actual->b->text == "2"); // din[2]
}

HB_TEST(lower_keeps_a_descending_for_generate_over_a_generic_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_descending_for_generate_over_a_generic_bound.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generates.size() == 1);
    HB_EXPECT(!m->generates[0]->ascending);
}

HB_TEST(lower_if_generate_selects_the_first_matching_branch)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_if_generate_selects_the_first_matching_branch.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // The condition uses a generic, so every branch stays, as an SV 'generate if'.
    HB_EXPECT(m->assigns.empty());
    HB_EXPECT(m->generates.size() == 1);
    HB_EXPECT(m->generates[0]->arms.size() == 3);
    HB_EXPECT(m->generates[0]->arms.back().condition == nullptr);
}

HB_TEST(lower_if_generate_selects_the_else_branch_when_nothing_else_matches)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_if_generate_selects_the_else_branch_when_nothing_else_matches.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    // The condition uses a generic, so every branch stays, as an SV 'generate if'.
    HB_EXPECT(m->assigns.empty());
    HB_EXPECT(m->generates.size() == 1);
    HB_EXPECT(m->generates[0]->arms.size() == 2);
    HB_EXPECT(m->generates[0]->arms.back().condition == nullptr);
}

HB_TEST(lower_if_generate_produces_nothing_when_no_branch_matches_and_there_is_no_else)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_if_generate_produces_nothing_when_no_branch_matches_and_there_is_no_else.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns.empty());
}

HB_TEST(lower_rejects_a_non_foldable_if_generate_condition)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_non_foldable_if_generate_condition.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// HDLConvert audit case: a signal driven by more than one concurrent
// assignment or process isn't synthesizable (no resolution function
// here), so it's a hard error, not "last write wins".
HB_TEST(lower_rejects_a_signal_driven_by_two_processes)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_signal_driven_by_two_processes.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_signal_driven_by_a_process_and_a_concurrent_assignment)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_a_signal_driven_by_a_process_and_a_concurrent_assignment.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_signal_driven_by_two_concurrent_assignments)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_signal_driven_by_two_concurrent_assignments.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// Regression pin: each unrolled iteration drives a different element
// of 'y', a real pattern that must never look like 8 drivers of 'y'.
HB_TEST(lower_a_for_generate_driving_separate_array_elements_is_not_flagged_as_multiple_drivers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_a_for_generate_driving_separate_array_elements_is_not_flagged_as_multiple_"
        "drivers.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
}

// Regression pin (found via run_corpus.py on tests/vhdl/corpus/record.vhd):
// two different fields of one record signal are independent drivers,
// not one signal driven twice.
HB_TEST(
    lower_does_not_flag_two_concurrent_assignments_to_different_record_fields_as_multiple_drivers)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/"
        "lower_does_not_flag_two_concurrent_assignments_to_different_record_fields_as_multiple_"
        "drivers.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
}

HB_TEST(lower_builds_a_sequential_assert_with_the_default_message_and_severity)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_a_sequential_assert_with_the_default_message_and_severity.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    const hb::ir::stmt &s = *m->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::ASSERT_STMT);
    HB_EXPECT(s.assert_message == "Assertion violation.");
    HB_EXPECT(s.assert_severity == severity_level::ERROR);
}

HB_TEST(lower_builds_a_sequential_assert_with_its_own_message_and_severity)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_a_sequential_assert_with_its_own_message_and_severity.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    const hb::ir::stmt &s = *m->processes[0].body[0];
    HB_EXPECT(s.assert_message == "a must be high");
    HB_EXPECT(s.assert_severity == severity_level::WARNING);
}

HB_TEST(lower_builds_a_synthetic_comb_process_for_a_concurrent_assert)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_builds_a_synthetic_comb_process_for_a_concurrent_assert.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.size() == 1);
    HB_EXPECT(m->processes[0].kind == process_kind::COMB);
    HB_EXPECT(m->processes[0].body.size() == 1);
    const hb::ir::stmt &s = *m->processes[0].body[0];
    HB_EXPECT(s.kind == stmt_kind::ASSERT_STMT);
    HB_EXPECT(s.assert_severity == severity_level::FAILURE);
}

HB_TEST(lower_builds_a_concurrent_assert_inside_a_block)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_concurrent_assert_inside_a_block.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.size() == 1);
    HB_EXPECT(m->processes[0].body[0]->kind == stmt_kind::ASSERT_STMT);
}

HB_TEST(lower_drops_a_sequential_assert_when_asked_to)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.drop_asserts = true;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_drops_a_sequential_assert_when_asked_to.vhd");
    hb::ir::module *m = parse_and_lower_with_options(vhdl_src, options, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.size() == 1);
    HB_EXPECT(m->processes[0].body.empty());
}

HB_TEST(lower_drops_a_concurrent_assert_when_asked_to)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::lower_options options;
    options.drop_asserts = true;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_drops_a_concurrent_assert_when_asked_to.vhd");
    hb::ir::module *m = parse_and_lower_with_options(vhdl_src, options, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes.empty());
}

HB_TEST(lower_builds_a_function_with_params_a_local_and_a_return)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_function_with_params_a_local_and_a_return.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "my_max");
    HB_EXPECT(fn.params.size() == 2);
    HB_EXPECT(fn.params[0].name == "x");
    HB_EXPECT(fn.return_type.width == 4);
    HB_EXPECT(fn.locals.size() == 1);
    HB_EXPECT(fn.locals[0].name == "r");
    HB_EXPECT(fn.body.size() == 2);
    HB_EXPECT(fn.body[1]->kind == stmt_kind::RETURN_STMT);
    // The call site resolves to a generic 'call' node naming the
    // function.
    const hb::ir::expr &call = *m->assigns[0].value;
    HB_EXPECT(call.kind == expr_kind::CALL);
    HB_EXPECT(call.text == "my_max");
    HB_EXPECT(call.args.size() == 2);
}

HB_TEST(lower_a_function_s_params_and_locals_do_not_leak_into_module_scope)
{
    // A function's params and locals never reach module scope, so they may share a later name.
    // Regression test: scope-exit cleanup once missed declared_names_, wrongly applying the
    // module-wide uniqueness set (ports, signals, process locals) to function-scoped names.
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_a_function_s_params_and_locals_do_not_leak_into_module_scope.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->ports.size() == 3);
}

HB_TEST(lower_rejects_a_call_with_the_wrong_argument_count)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_call_with_the_wrong_argument_count.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_rejects_a_duplicate_function_declaration)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_duplicate_function_declaration.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// NEORV32 whole core (docs/CHECKLIST.md M4): std_ulogic/std_ulogic_vector
// are real aliases for std_logic/std_logic_vector, not a separate type.
HB_TEST(lower_resolves_std_ulogic_and_std_ulogic_vector_as_std_logic_aliases)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_resolves_std_ulogic_and_std_ulogic_vector_as_std_logic_aliases.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->ports[0].kind.width == 4);
}

// A package-level 'type ... is record' and a record-typed constant (named-field aggregate) are
// visible to, and lowered by, an architecture that uses the package: the core shape NEORV32's bus
// interfaces need.
HB_TEST(lower_builds_a_package_record_type_and_constant)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_package_record_type_and_constant.vhd");
    hb::ir::module *m = parse_and_lower_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->record_types.empty()); // it belongs to the package's own SV package
    HB_EXPECT(m->assigns[0].value->kind == expr_kind::RECORD_CONSTRUCT);
    HB_EXPECT(m->assigns[0].value->field_names.size() == 2);
}

// A package's own function (prototype in the declaration, body in the
// package body) is callable from an architecture that uses it, same as
// an architecture-local one already is.
HB_TEST(lower_calls_a_package_level_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_calls_a_package_level_function.vhd");
    hb::ir::module *m = parse_and_lower_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    HB_EXPECT(m->functions[0].name == "is_zero_f");
}

// `integer`/`natural`/`positive` as a real type (docs/CHECKLIST.md M4's "NEORV32 whole core"): a
// 32-bit signed vector, matching GHDL's (and VHDL's minimum) `integer` width, used for a function's
// parameter, local and return, and for a plain signal.
HB_TEST(lower_builds_a_function_with_integer_params_and_return)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_function_with_integer_params_and_return.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.params[0].kind.width == 32);
    HB_EXPECT(fn.params[0].kind.is_signed);
    HB_EXPECT(fn.return_type.width == 32);
    HB_EXPECT(fn.return_type.is_signed);
    HB_EXPECT(fn.locals[0].kind.width == 32);
    HB_EXPECT(m->signals[0].kind.width == 32);
}

// `boolean` as a real type (docs/CHECKLIST.md M4's "NEORV32 whole
// core"): a 1-bit unsigned value, with `true`/`false` as real literals
// (new: neither existed anywhere in this project before).
HB_TEST(lower_builds_a_function_with_a_boolean_param_and_return)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_a_function_with_a_boolean_param_and_return.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.params[1].kind.width == 1);
    HB_EXPECT(!fn.params[1].kind.is_signed);
    HB_EXPECT(fn.return_type.width == 1);
    // The call site's own 'true' argument lowers to a plain bit constant.
    const hb::ir::expr &cond = *m->assigns[0].value;
    HB_EXPECT(cond.kind == expr_kind::COND);
    HB_EXPECT(cond.a->kind == expr_kind::CALL);
    HB_EXPECT(cond.a->args[1]->kind == expr_kind::BIT_CONST);
    HB_EXPECT(cond.a->args[1]->text == "1");
}

// A `boolean` entity generic (docs/CHECKLIST.md M4's "NEORV32 whole
// core"): NEORV32's real `neorv32_top` has dozens of these.
HB_TEST(lower_accepts_a_boolean_generic_with_a_true_default)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_accepts_a_boolean_generic_with_a_true_default.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generics.size() == 1);
    HB_EXPECT(m->generics[0].name == "ENABLE_FOO");
    HB_EXPECT(m->generics[0].default_value == "1");
    HB_EXPECT(m->generics[0].is_boolean);
}

// A sequential 'for ... loop' (docs/CHECKLIST.md M4's "NEORV32 whole core"): fully unrolled, as
// for-generate is. '**' lowers here since both sides fold: `i` is the now-literal unrolled loop
// variable (NEORV32's 'index_size_f').
HB_TEST(lower_fully_unrolls_a_sequential_for_loop)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_fully_unrolls_a_sequential_for_loop.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    // 4 unrolled iterations' own 'if', plus the loop's trailing 'return 4;'.
    HB_EXPECT(fn.body.size() == 5);
    HB_EXPECT(fn.body[0]->kind == stmt_kind::IF_STMT);
    HB_EXPECT(fn.body[0]->branches[0].condition->a->text == "1"); // 2**0
    HB_EXPECT(fn.body[0]->branches[0].body[0]->value->text == "0");
    HB_EXPECT(fn.body[3]->branches[0].condition->a->text == "8"); // 2**3
    HB_EXPECT(fn.body[4]->kind == stmt_kind::RETURN_STMT);
    HB_EXPECT(fn.body[4]->value->text == "4");
}

HB_TEST(lower_rejects_a_non_constant_exponentiation)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_a_non_constant_exponentiation.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// An unconstrained vector parameter (docs/CHECKLIST.md M4's "NEORV32 whole core"): real VHDL's
// polymorphic-width subprogram, specialized to one concrete-width copy per distinct width used
// (NEORV32's 'or_reduce_f').
HB_TEST(lower_specializes_an_unconstrained_function_per_call_site_width)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_specializes_an_unconstrained_function_per_call_site_width.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 2);
    HB_EXPECT(m->functions[0].name == "or_reduce_f_8");
    HB_EXPECT(m->functions[0].params[0].kind.width == 8);
    HB_EXPECT(m->functions[1].name == "or_reduce_f_4");
    HB_EXPECT(m->functions[1].params[0].kind.width == 4);
    const hb::ir::expr &call8 = *m->assigns[0].value;
    HB_EXPECT(call8.kind == expr_kind::CALL);
    HB_EXPECT(call8.text == "or_reduce_f_8");
    const hb::ir::expr &call4 = *m->assigns[1].value;
    HB_EXPECT(call4.text == "or_reduce_f_4");
}

// `'length`/`'low` on the same unconstrained parameter, used by a
// function-local variable's own declared width and inside the loop
// body (NEORV32's own 'bit_rev_f').
HB_TEST(lower_specializes_bit_rev_f_using_length_based_locals)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_specializes_bit_rev_f_using_length_based_locals.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "bit_rev_f_8");
    HB_EXPECT(fn.params[0].kind.width == 8);
    HB_EXPECT(fn.return_type.width == 8);
    HB_EXPECT(fn.locals[0].kind.width == 8);
    // 8 unrolled iterations' own indexed assignment, plus the trailing
    // 'return r;'.
    HB_EXPECT(fn.body.size() == 9);
}

HB_TEST(lower_sizes_a_specialization_from_a_compound_argument)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_sizes_a_specialization_from_a_compound_argument.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions[0].name == "or_reduce_f_4");
}

// More than one unconstrained parameter, agreeing on the same actual
// width at a given call (NEORV32's own 'sel_suv_f', a two-way mux).
HB_TEST(lower_specializes_a_function_with_two_unconstrained_parameters)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_specializes_a_function_with_two_unconstrained_parameters.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "sel_suv_f_8");
    HB_EXPECT(fn.params[1].kind.width == 8);
    HB_EXPECT(fn.params[2].kind.width == 8);
    HB_EXPECT(fn.return_type.width == 8);
}

HB_TEST(lower_rejects_mismatched_widths_across_unconstrained_parameters)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_mismatched_widths_across_unconstrained_parameters.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// A constant-bounded slice read as a value expression ('a(7 downto 4)'), not an assignment target.
// NEORV32's 'to_hexstring_f' needs this as a nested call argument (see the composition test below).
HB_TEST(lower_reads_a_constant_bounded_slice_as_a_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_reads_a_constant_bounded_slice_as_a_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns.size() == 1);
    const hb::ir::expr *value = m->assigns[0].value;
    HB_EXPECT(value->kind == hb::ir::expr_kind::SLICE);
    HB_EXPECT(value->slice_hi == 7);
    HB_EXPECT(value->slice_lo == 4);
}

// NEORV32's 'to_hexchar_f': a 'character'-returning function with a constrained parameter,
// a 'string' local sized by a literal, a whole-value string literal assignment, a returned '?'
// (as its ASCII code, the return type being 'character'), and an indexed string read.
HB_TEST(lower_declares_a_character_and_string_typed_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_declares_a_character_and_string_typed_function.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "to_hexchar_f");
    HB_EXPECT(fn.return_type.is_char);
    HB_EXPECT(fn.return_type.width == 8);
    HB_EXPECT(fn.locals.size() == 1);
    HB_EXPECT(fn.locals[0].kind.is_string);
    HB_EXPECT(fn.locals[0].kind.width == 16); // 'string(1 to 16)', pre-sized
    // 'hex_v := "..";' (assign), then the 'if'.
    HB_EXPECT(fn.body.size() == 2);
    HB_EXPECT(fn.body[0]->value->kind == hb::ir::expr_kind::STRING_CONST);
    HB_EXPECT(fn.body[0]->value->text == "0123456789abcdef");
    const hb::ir::stmt &if_stmt = *fn.body[1];
    HB_EXPECT(if_stmt.kind == hb::ir::stmt_kind::IF_STMT);
    const hb::ir::expr *then_return = if_stmt.branches[0].body[0]->value;
    HB_EXPECT(then_return->kind == hb::ir::expr_kind::INT_CONST);
    HB_EXPECT(then_return->text == "63"); // '?' is ASCII 63, not a std_ulogic value
    const hb::ir::expr *else_return = if_stmt.branches[1].body[0]->value;
    HB_EXPECT(else_return->kind == hb::ir::expr_kind::INDEX);
}

// NEORV32's 'sel_string_f': both parameters and the return type are unconstrained 'string's. Unlike
// an unconstrained vector, this never needs per-call-site specialization (SV's 'string' is
// dynamically sized), so it lowers once however many call sites use it.
HB_TEST(lower_accepts_unconstrained_string_parameters_and_returns)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_accepts_unconstrained_string_parameters_and_returns.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "sel_string_f");
    HB_EXPECT(fn.params[1].kind.is_string);
    HB_EXPECT(fn.params[1].kind.width == 0); // unconstrained: never pre-sized
    HB_EXPECT(fn.params[2].kind.is_string);
    HB_EXPECT(fn.return_type.is_string);
    HB_EXPECT(m->signals.size() == 1);
    HB_EXPECT(m->signals[0].kind.is_string);
    HB_EXPECT(m->signals[0].kind.width == 2); // 'string(1 to 2)'
    HB_EXPECT(m->assigns.size() == 2);
    const hb::ir::expr *call = m->assigns[0].value;
    HB_EXPECT(call->kind == hb::ir::expr_kind::CALL);
    HB_EXPECT(call->args.size() == 3);
    HB_EXPECT(call->args[1]->kind == hb::ir::expr_kind::STRING_CONST);
    HB_EXPECT(call->args[1]->text == "ab");
    HB_EXPECT(call->args[2]->text == "cd");
}

// The real wall this bullet was built to fix: NEORV32's 'to_hexstring_f' (an unconstrained
// vector parameter) needs a general for-loop bound and a slice as a nested call argument.
// With 'to_hexchar_f' (previous test), it is what converting neorv32_package.vhd surfaced.
HB_TEST(lower_specializes_a_function_using_a_parenthesized_length_bound_and_a_slice_argument)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/"
        "lower_specializes_a_function_using_a_parenthesized_length_bound_and_a_slice_argument."
        "vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 2);
    const hb::ir::function *specialized = nullptr;
    for (const hb::ir::function &fn : m->functions) {
        if (fn.name == "to_hexstring_f_8") {
            specialized = &fn;
        }
    }
    HB_EXPECT(specialized != nullptr);
    HB_EXPECT(specialized->return_type.is_string);
    HB_EXPECT(specialized->locals[0].kind.is_string);
    HB_EXPECT(specialized->locals[0].kind.width == 2); // (8/4) = 2 hex digits
    // 2 unrolled iterations' own indexed assignment, plus the trailing
    // 'return v;'.
    HB_EXPECT(specialized->body.size() == 3);
    const hb::ir::expr *first_arg = specialized->body[0]->value->args[0];
    HB_EXPECT(first_arg->kind == hb::ir::expr_kind::SLICE);
    HB_EXPECT(first_arg->slice_hi == 7);
    HB_EXPECT(first_arg->slice_lo == 4);
    const hb::ir::expr *second_arg = specialized->body[1]->value->args[0];
    HB_EXPECT(second_arg->slice_hi == 3);
    HB_EXPECT(second_arg->slice_lo == 0);
}

HB_TEST(lower_rejects_a_string_typed_port)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_rejects_a_string_typed_port.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// A for loop bound as a general parenthesized expression over plain literals ('(8/2)-1'), with no
// unconstrained parameter: the same folding the specialization test above uses against a
// parameter's width, here against compile-time arithmetic alone.
HB_TEST(lower_folds_a_parenthesized_constant_expression_as_a_for_loop_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_folds_a_parenthesized_constant_expression_as_a_for_loop_bound.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    // 'v := a;', 4 unrolled iterations' own indexed assignment ('(8/2)-1'
    // folds to 3, so i = 0..3), plus the trailing 'return v(3 downto 0);'.
    HB_EXPECT(fn.body.size() == 6);
}

// A 'string' local whose declared length can't be resolved (its '<name>'length base is not the
// unconstrained parameter being specialized) is a clear error, not silently left un-pre-sized: an
// indexed write would vanish from the generated SV, since SV's 'string' never auto-extends.
HB_TEST(lower_rejects_an_unresolvable_string_length)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_rejects_an_unresolvable_string_length.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

// No unconstrained vector parameter, but a return type sized by a plain 'natural' parameter's
// value (NEORV32's 'replicate_f'): used for the return width, a local's own bound ('n-1 downto
// 0'), and a non-constant '(others => ..)' fill, which becomes SV's sized replication.
HB_TEST(lower_specializes_a_function_sized_by_a_plain_parameter_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_specializes_a_function_sized_by_a_plain_parameter_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions.size() == 1);
    const hb::ir::function &fn = m->functions[0];
    HB_EXPECT(fn.name == "replicate_f_8");
    HB_EXPECT(fn.return_type.width == 8);
    HB_EXPECT(fn.locals[0].kind.width == 8);
    HB_EXPECT(fn.body[0]->value->kind == hb::ir::expr_kind::REPLICATE);
    HB_EXPECT(fn.body[0]->value->replicate_count == 8);
}

HB_TEST(lower_rejects_an_unconstrained_return_with_no_sizing_parameter)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "lower/lower_rejects_an_unconstrained_return_with_no_sizing_parameter.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(m == nullptr);
}

HB_TEST(lower_sizes_a_return_from_the_returned_variable)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_sizes_a_return_from_the_returned_variable.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions[0].return_type.width == 8);
}

// An architecture's own constants become localparams. One derived from a generic keeps both
// the widths and the slice bounds that use it symbolic; an independent one is just a number.
HB_TEST(lower_emits_local_constants_as_localparams)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_emits_local_constants_as_localparams.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->localparams.size() == 2);
    HB_EXPECT(m->localparams[0].name == "aw_c");
    HB_EXPECT(m->localparams[0].value->kind == hb::ir::expr_kind::CALL);
    HB_EXPECT(m->localparams[0].function_index == 1); // after clog_f
    HB_EXPECT(m->signals[0].kind.width == 4);
    HB_EXPECT(m->signals[0].kind.width_expr == "aw_c-1");
    HB_EXPECT(m->signals[1].kind.width == 3);
    HB_EXPECT(m->signals[1].kind.width_expr.empty());
    HB_EXPECT(m->assigns[0].value->slice_hi_expr != nullptr);
    HB_EXPECT(m->assigns[1].value->slice_hi_expr == nullptr);
}

namespace
{

bool fails_to_lower(const char *snippet)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(snippet);
    return parse_and_lower(vhdl_src, a, diagnostics) == nullptr && diagnostics.has_errors();
}

} // namespace

HB_TEST(lower_rejects_unsupported_uses_of_local_constants)
{
    HB_EXPECT(fails_to_lower("lower/lower_rejects_an_assignment_to_a_constant.vhd"));
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_constant_of_the_wrong_width.vhd"));
    HB_EXPECT(fails_to_lower("lower/lower_rejects_an_array_typed_constant.vhd"));
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_constant_that_cannot_be_evaluated.vhd"));
}

// A function local's ':= <value>' opens the body on every call. A process variable's would
// apply only once, which has no translation here, so it is rejected rather than dropped.
HB_TEST(lower_keeps_a_function_local_s_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_function_local_s_initial_value.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->functions[0].body.size() == 3);
    HB_EXPECT(m->functions[0].body[0]->target == "acc");
    HB_EXPECT(m->functions[0].body[0]->value->text == "5");
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_process_variable_s_initial_value.vhd"));
}

// Field, index and slice suffixes compose, in either order. A slice of a signed field stays
// signed, and 'resize' takes its sign bit from the underlying vector, not from the slice.
HB_TEST(lower_builds_chained_field_index_and_slice_reads)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_builds_chained_field_index_and_slice_reads.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].value->kind == hb::ir::expr_kind::INDEX);
    HB_EXPECT(m->assigns[0].value->a->kind == hb::ir::expr_kind::FIELD);
    HB_EXPECT(m->assigns[1].value->kind == hb::ir::expr_kind::SLICE);
    HB_EXPECT(m->assigns[1].value->a->kind == hb::ir::expr_kind::FIELD);
    // {sign replicated, value}: the sign bit is req.data's bit 5.
    const hb::ir::expr *sign = m->assigns[2].value->a->a;
    HB_EXPECT(sign->kind == hb::ir::expr_kind::SLICE);
    HB_EXPECT(sign->a->kind == hb::ir::expr_kind::FIELD);
    HB_EXPECT(sign->slice_hi == 5);
    HB_EXPECT(m->assigns[3].value->kind == hb::ir::expr_kind::INDEX);
    HB_EXPECT(m->assigns[3].value->a->kind == hb::ir::expr_kind::INDEX);
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_slice_of_a_slice.vhd"));
}

// A level test ahead of the clock edge is an asynchronous reset, as synthesis reads it.
HB_TEST(lower_builds_an_asynchronous_reset)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_builds_an_asynchronous_reset.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->processes[0].kind == hb::ir::process_kind::FF);
    HB_EXPECT(m->processes[0].resets.size() == 1);
    HB_EXPECT(m->processes[0].resets[0].signal == "rst");
    HB_EXPECT(m->processes[0].resets[0].edge == hb::ir::clock_edge::NEG);
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_compound_asynchronous_condition.vhd"));
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_clock_missing_from_the_sensitivity_list.vhd"));
}

// A target deeper than 'name', 'name(i)' or 'name.f' is carried as an expression, and writes
// to parts of one signal from separate assignments are not multiple drivers.
HB_TEST(lower_builds_composed_assignment_targets)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("lower/lower_builds_composed_assignment_targets.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].target_expr != nullptr);
    HB_EXPECT(m->assigns[0].target_expr->kind == hb::ir::expr_kind::SLICE);
    HB_EXPECT(m->processes[0].body[0]->target_expr != nullptr);
    HB_EXPECT(fails_to_lower("lower/lower_rejects_a_part_of_a_constant_as_a_target.vhd"));
}

HB_TEST(lower_fills_a_generic_width_with_a_run_time_bit)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_fills_a_generic_width_with_a_run_time_bit.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].value->kind == hb::ir::expr_kind::PATTERN);
}

// With no value to unroll with, the loop stays one, over a genvar.
HB_TEST(lower_keeps_a_for_generate_over_an_unvalued_generic)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_keeps_a_for_generate_over_an_unvalued_generic.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->generates.size() == 1);
    HB_EXPECT(m->generates[0]->genvar == "i");
}

HB_TEST(lower_rejects_positions_of_an_argument_that_starts_above_zero)
{
    HB_EXPECT(
        fails_to_lower("lower/lower_rejects_positions_of_an_argument_that_starts_above_zero.vhd"));
}

HB_TEST(lower_maps_conversions_and_vector_attributes)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("lower/lower_maps_conversions_and_vector_attributes.vhd");
    hb::ir::module *m = parse_and_lower(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(m != nullptr);
    HB_EXPECT(m->assigns[0].value->kind == hb::ir::expr_kind::SIZE_CAST);
    HB_EXPECT(m->assigns[0].value->text == "4");
    HB_EXPECT(m->assigns[1].value->kind == hb::ir::expr_kind::INDEX);
    HB_EXPECT(m->assigns[2].value->slice_hi == 6);
    HB_EXPECT(m->assigns[3].value->kind == hb::ir::expr_kind::SIGNED_CAST);
    // A 'to' vector would come out with its bits reversed, so it is refused.
    HB_EXPECT(fails_to_lower("lower/lower_rejects_an_ascending_vector.vhd"));
}

namespace
{

// The errors of one process in a small entity, with every '--opt <name>=error' on.
std::string refused(const std::string &declarations, const std::string &body)
{
    std::string text = "entity e is port (clk, d : in std_logic; q, r : out std_logic); end;\n"
                       "architecture a of e is\n" +
                       declarations + "begin\n" + body + "\nend;\n";
    hb::vhdl::lower_options options;
    options.refuse = {true, true, true, true, true, true, true};
    arena a;
    diagnostic_engine diagnostics;
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (file.entities.empty() || file.architectures.empty()) {
        return "no entity";
    }
    hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0], {}, {},
                    options);
    std::string out;
    for (const auto &d : diagnostics.diagnostics()) {
        if (d.level == hb::common::severity::ERROR) {
            out += d.message + "\n";
        }
    }
    return out;
}

bool names(const std::string &errors, std::string_view option)
{
    return errors.find(std::format("--opt {}=error", option)) != std::string::npos;
}

std::string clocked(const std::string &variable, const std::string &body)
{
    return "process (clk) is " + variable + " begin if rising_edge(clk) then " + body +
           " end if; end process;";
}

} // namespace

HB_TEST(lower_refusals_pass_what_needs_none_of_those_conversions)
{
    // An unused record type, exact values, and variables assigned on every path before use.
    std::string types = "type pair is record x : std_logic; end record;\n"
                        "signal s : std_logic_vector(1 downto 0);\n";
    std::string body = "s <= \"0Z\"; r <= 'X';\n" +
                       clocked("variable v, w : std_logic;",
                               "if d = '1' then v := d; else v := '0'; end if; "
                               "case d is when '1' => w := v; when others => w := '0'; "
                               "end case; q <= w;");
    HB_EXPECT(refused(types, body).empty());
}

HB_TEST(lower_refusals_name_their_option)
{
    std::string none;
    HB_EXPECT(names(refused("type pair is record x : std_logic; end record;\nsignal p : pair;\n",
                            "p.x <= d; q <= p.x; r <= d;"),
                    "record"));
    for (const char *value : {"'H'", "'L'", "'W'", "'U'", "'-'"}) {
        HB_EXPECT(names(refused(none, std::format("q <= {}; r <= d;", value)), "nine-value"));
    }
    HB_EXPECT(names(refused("signal s : std_logic_vector(1 downto 0);\n", "s <= \"1H\"; q <= d;"),
                    "nine-value"));
    HB_EXPECT(names(refused("signal s : std_logic := '0';\n", "q <= s; r <= d;"), "init-value"));
    HB_EXPECT(names(refused(none, "process is begin wait until rising_edge(clk); q <= d; "
                                  "end process;"),
                    "wait-process"));
    HB_EXPECT(
        names(refused("shared variable s : std_logic;\n", clocked("", "s := d;")), "shared-var"));
}

HB_TEST(lower_refuses_a_signal_read_and_assigned_even_by_one_bit)
{
    std::string s = "signal s : std_logic_vector(1 downto 0);\n";
    for (const char *read :
         {"q <= s(0);", "q <= s(1) and d;", "if s(0) = '1' then q <= d; end if;"}) {
        std::string body =
            std::format("process (all) begin s <= \"00\"; {} s(0) <= d; end process;", read);
        HB_EXPECT(names(refused(s, body), "read-after-write"));
    }
    HB_EXPECT(refused(s, "process (all) begin s(0) <= d; q <= d; end process;").empty());
}

HB_TEST(lower_refuses_a_variable_that_may_hold_a_value_between_runs)
{
    std::string v = "variable v : std_logic_vector(1 downto 0);";
    for (const char *body :
         {"v := not v; q <= v(0);", "if d = '1' then v := \"00\"; end if; q <= v(0);",
          "v(0) := d; q <= v(1);", "q <= v(0); v := \"00\";",
          "for i in 0 to 1 loop v := \"00\"; end loop; q <= v(0);",
          "case d is when '1' => v := \"00\"; when others => null; end case; q <= v(0);"}) {
        HB_EXPECT(names(refused("", clocked(v, body)), "state-variable"));
    }
    for (const char *body :
         {"v := \"00\"; for i in 0 to 1 loop v(i) := d; end loop; q <= v(0);",
          "if d = '1' then v := \"00\"; elsif d = '0' then v := \"11\"; else v := \"01\"; end if; "
          "q <= v(0);"}) {
        HB_EXPECT(refused("", clocked(v, body)).empty());
    }
}

HB_TEST(lower_makes_read_after_write_copies_in_a_block_of_their_own)
{
    // Inside the process, a simulator would not rerun it when the copied signal changes.
    arena a;
    diagnostic_engine diagnostics;
    hb::ir::module *m = parse_and_lower(
        "entity e is port (d : in bit_vector(1 downto 0); z : out bit); end;\n"
        "architecture r of e is\n"
        "  type mem_t is array (0 to 1) of bit_vector(0 downto 0);\n"
        "  signal q : bit_vector(1 downto 0);\n"
        "  signal s : mem_t := (\"1\", \"0\");\n"
        "begin\n"
        "  process (all) begin q <= d; s(1)(0) <= q(0); z <= s(0)(0); end process;\n"
        "end;\n",
        a, diagnostics);
    HB_EXPECT(m != nullptr && m->processes.size() == 2);
    if (m == nullptr || m->processes.size() != 2) {
        return;
    }
    HB_EXPECT(m->processes[0].is_copy && !m->processes[1].is_copy);
    HB_EXPECT(m->processes[0].body.size() == 2);
    HB_EXPECT(m->processes[1].body.size() == 3);
    // The memory's copy starts as the memory does: nothing may ever rerun the copy.
    for (const hb::ir::signal &signal : m->signals) {
        HB_EXPECT(signal.init_values.size() == (signal.name.starts_with("s") ? 2U : 0U));
    }
}
