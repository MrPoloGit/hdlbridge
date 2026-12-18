// test_sv_emitter.cpp - behavior: rendering IR modules as SystemVerilog,
// end to end from VHDL source through lexing, parsing and lowering.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "ir/split_clocked.hpp"
#include "testing.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "vhdl/parser.hpp"

using hb::common::arena;
using hb::common::diagnostic_engine;
using hb::vhdl::lexer;
using hb::vhdl::parser;

namespace
{

std::string compile_to_sv(std::string_view text, arena &a, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    if (!m) {
        return {};
    }
    return hb::emit::emit_systemverilog(*m, "test.vhd");
}

// Same as compile_to_sv, but with `text`'s package (one decl, one optional body) merged in first,
// mirroring driver/main.cpp's build_package_registry/merge_used_packages sequence
// (docs/CHECKLIST.md M4's "NEORV32 whole core").
std::string compile_to_sv_with_package(std::string_view text, arena &a,
                                       diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty() ||
        file.packages.empty()) {
        return {};
    }
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    hb::vhdl::vector_constant_table vector_constants;
    const hb::vhdl::package_body *body =
        file.package_bodies.empty() ? nullptr : file.package_bodies[0];
    hb::vhdl::fold_package_constants(diagnostics, "test.vhd", *file.packages[0], body, constants,
                                     record_constants, vector_constants);
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0],
                        constants, {}, {}, file.packages[0]->types, {}, record_constants,
                        file.packages[0]->components, vector_constants);
    if (!m) {
        return {};
    }
    hb::ir::type_package *types = hb::vhdl::lower_package_types(
        a, diagnostics, "test.vhd", file.packages[0]->name, file.packages[0]->types, constants);
    if (!types) {
        return {};
    }
    return hb::emit::emit_type_package(*types, "test.vhd") +
           hb::emit::emit_systemverilog(*m, "test.vhd");
}

// Same as compile_to_sv, but checking `text`'s own instance statements
// (docs/CHECKLIST.md M4's "instances, port maps") against `entities`
// instead of an empty registry.
std::string compile_to_sv_with_entities(std::string_view text,
                                        const hb::vhdl::entity_registry &entities, arena &a,
                                        diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m = hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0],
                                        *file.architectures[0], {}, entities);
    if (!m) {
        return {};
    }
    return hb::emit::emit_systemverilog(*m, "test.vhd");
}

// As compile_to_sv, carrying the source's comments over.
std::string compile_with_comments(std::string_view text, arena &a, diagnostic_engine &diagnostics)
{
    hb::common::comment_table comments;
    lexer lex(text, "test.vhd", diagnostics, &comments);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    if (!m) {
        return {};
    }
    return hb::emit::emit_systemverilog(*m, "test.vhd", nullptr, {}, &comments);
}

// As compile_to_sv, with the clocked processes split; 'kept' gets the reasons for any left whole.
std::string compile_split(std::string_view text, arena &a, diagnostic_engine &diagnostics,
                          std::vector<std::string> &kept)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    if (!m) {
        return {};
    }
    kept = hb::ir::split_clocked_processes(*m, a);
    return hb::emit::emit_systemverilog(*m, "test.vhd");
}

// Same as compile_to_sv, but with a '--style'-shaped style_options
// (docs/PLAN.md section 5) applied to the emitted text.
std::string compile_to_sv_with_style(std::string_view text, const hb::emit::style_options &style,
                                     arena &a, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    if (!m) {
        return {};
    }
    return hb::emit::emit_systemverilog(*m, "test.vhd", nullptr, style);
}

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

const std::string kSubEntity = read_vhdl_snippet("emitter/shared/sub_entity.vhd");

// Same entity, with one architecture named 'rtl', for the explicit-architecture-selection test
// below: it needs a real last-declared architecture to match (see lower.hpp's entity_signature).
const std::string kSubEntityWithArch = read_vhdl_snippet("emitter/shared/sub_entity_with_arch.vhd");

} // namespace

// Name test: every other test uses all-lowercase names, which would
// look the same whether or not case were preserved. This one would
// actually catch a silent lower-casing regression.
HB_TEST(emitter_keeps_the_declaration_s_own_mixed_case_spelling)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_keeps_the_declaration_s_own_mixed_case_spelling.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("module MyCounter (") != std::string::npos);
    HB_EXPECT(sv.find("input  logic ClkIn") != std::string::npos);
    HB_EXPECT(sv.find("output logic [3:0] CountOut") != std::string::npos);
    HB_EXPECT(sv.find("logic [3:0] CountReg;") != std::string::npos);
    HB_EXPECT(sv.find("always_ff @(posedge ClkIn) begin") != std::string::npos);
    HB_EXPECT(sv.find("CountReg <= (CountReg + 1);") != std::string::npos);
    HB_EXPECT(sv.find("assign CountOut = CountReg;") != std::string::npos);
}

HB_TEST(emitter_spells_every_reference_as_its_declaration_does)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_spells_every_reference_as_its_declaration_does.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("always_ff @(posedge Clk) begin") != std::string::npos);
    HB_EXPECT(sv.find("Count <= (Count + Step);") != std::string::npos);
    HB_EXPECT(sv.find("assign Value = Count;") != std::string::npos);
}

HB_TEST(emitter_keeps_a_vector_s_declared_low_bound)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_keeps_a_vector_s_declared_low_bound.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("input  logic [7:4] a") != std::string::npos);
    HB_EXPECT(sv.find("assign y = a[7];") != std::string::npos);
}

HB_TEST(emitter_declares_an_array_in_its_own_direction)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_declares_an_array_in_its_own_direction.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic s [3:0] = '{1'b1, 1'b0, 1'b0, 1'b0};") != std::string::npos);
}

HB_TEST(emitter_wraps_vector_arithmetic_inside_a_concatenation)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_wraps_vector_arithmetic_inside_a_concatenation.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("4'((a + 1))") != std::string::npos);
}

HB_TEST(emitter_skips_a_translate_off_region)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_skips_a_translate_off_region.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign y = a;") != std::string::npos);
    HB_EXPECT(sv.find("assign z") == std::string::npos);
}

HB_TEST(emitter_counts_a_range_loop_from_the_left)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_counts_a_range_loop_from_the_left.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("for (int i = 3; i >= 0; i--) begin") != std::string::npos);
    HB_EXPECT(sv.find("break;") != std::string::npos);
}

HB_TEST(emitter_formats_a_built_report_message)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_formats_a_built_report_message.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("$info(\"width %0d\", WIDTH)") != std::string::npos);
}

HB_TEST(emitter_renders_a_selected_assignment_as_conditions)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_selected_assignment_as_conditions.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("? 1'b1 : 1'b0") != std::string::npos);
}

HB_TEST(emitter_keeps_a_loop_over_a_generic_as_a_generate)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_keeps_a_loop_over_a_generic_as_a_generate.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("for (genvar i = 0; i <= (N - 1); i++) begin : g") != std::string::npos);
    HB_EXPECT(sv.find("hb_check") == std::string::npos);
}

HB_TEST(emitter_renders_an_incomplete_process_as_always_latch)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_an_incomplete_process_as_always_latch.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(diagnostics.diagnostics().size() == 1);
    HB_EXPECT(diagnostics.diagnostics()[0].code == "LATCH");
    HB_EXPECT(sv.find("always_latch begin") != std::string::npos);
    HB_EXPECT(sv.find("always_comb begin") != std::string::npos);
}

// As a bare '0' it would widen the condition, and '~' of 32 bits is true either way.
HB_TEST(emitter_keeps_a_package_boolean_one_bit)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_keeps_a_package_boolean_one_bit.vhd");
    std::string sv = compile_to_sv_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("localparam logic sim_c = 1'b0;") != std::string::npos);
    HB_EXPECT(sv.find("(~(EN | (EN & sim_c)))") != std::string::npos);
}

// With one element by default, the bounds' values are equal and say nothing of the direction.
HB_TEST(emitter_keeps_an_array_s_direction_when_it_has_one_element)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_keeps_an_array_s_direction_when_it_has_one_element.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign lowest = words[0];") != std::string::npos);
    HB_EXPECT(sv.find("assign highest = words[(N - 1)];") != std::string::npos);
}

HB_TEST(emitter_renders_ports_and_a_clocked_process_with_reset)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_ports_and_a_clocked_process_with_reset.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("module counter (") != std::string::npos);
    HB_EXPECT(sv.find("input  logic clk") != std::string::npos);
    HB_EXPECT(sv.find("output logic [3:0] count") != std::string::npos);
    HB_EXPECT(sv.find("logic [3:0] count_i;") != std::string::npos);
    HB_EXPECT(sv.find("always_ff @(posedge clk or posedge rst) begin") != std::string::npos);
    HB_EXPECT(sv.find("if (rst == 1'b1) begin") != std::string::npos);
    HB_EXPECT(sv.find("count_i <= '0;") != std::string::npos);
    HB_EXPECT(sv.find("end else begin") != std::string::npos);
    HB_EXPECT(sv.find("count_i <= (count_i + 1);") != std::string::npos);
    // no leftover rising_edge/elsif structure: the clock check is implicit
    // in the always_ff trigger, as plain 'if (rst)'..'else' (see
    // lower_classifies_clocked_process_as_ff_and_drops_the_edge_check).
    HB_EXPECT(sv.find("rising_edge") == std::string::npos);
    HB_EXPECT(sv.find("assign count = count_i;") != std::string::npos);
    HB_EXPECT(sv.find("endmodule") != std::string::npos);
}

HB_TEST(emitter_renders_combinational_process_as_always_comb)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_combinational_process_as_always_comb.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("always_comb begin") != std::string::npos);
    HB_EXPECT(sv.find("y = (a & b);") != std::string::npos); // blocking '=', not '<='
}

HB_TEST(emitter_renders_concatenation_and_logical_operators)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_concatenation_and_logical_operators.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign y = {a, b};") != std::string::npos);
}

HB_TEST(emitter_renders_module_with_no_ports)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_renders_module_with_no_ports.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("module e;\n") != std::string::npos);
}

HB_TEST(emitter_renders_case_statement_with_default)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_case_statement_with_default.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("case (sel)") != std::string::npos);
    HB_EXPECT(sv.find("2'b00, 2'b01: begin") != std::string::npos);
    HB_EXPECT(sv.find("default: begin") != std::string::npos);
    HB_EXPECT(sv.find("endcase") != std::string::npos);
}

HB_TEST(emitter_uses_blocking_assignment_for_a_variable_in_a_clocked_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_uses_blocking_assignment_for_a_variable_in_a_clocked_process.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("always_ff @(posedge clk) begin") != std::string::npos);
    HB_EXPECT(sv.find("count = (count + 1);") != std::string::npos); // variable: blocking
    HB_EXPECT(sv.find("q <= count;") != std::string::npos);          // signal: non-blocking
}

HB_TEST(emitter_escapes_a_port_name_that_collides_with_a_sv_keyword)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_escapes_a_port_name_that_collides_with_a_sv_keyword.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Escaped consistently at the declaration and at every use.
    HB_EXPECT(sv.find("input  logic \\logic ") != std::string::npos);
    HB_EXPECT(sv.find("assign y = \\logic ;") != std::string::npos);
}

HB_TEST(emitter_records_escaped_names_in_the_name_map)
{
    arena a;
    diagnostic_engine diagnostics;
    lexer lex("entity e is\n"
              "  port (logic : in std_logic; y : out std_logic);\n"
              "end e;\n"
              "architecture rtl of e is\n"
              "begin\n"
              "  y <= logic;\n"
              "end rtl;\n",
              "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    std::vector<hb::emit::name_mapping> name_map;
    hb::emit::emit_systemverilog(*m, "test.vhd", &name_map);
    HB_EXPECT(name_map.size() == 1);
    HB_EXPECT(name_map[0].original == "logic");
    HB_EXPECT(name_map[0].renamed == "\\logic ");
}

HB_TEST(emitter_shadows_a_signal_read_after_it_is_written_in_a_comb_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_shadows_a_signal_read_after_it_is_written_in_a_comb_process.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("s__rw0 = s;") != std::string::npos);
    HB_EXPECT(sv.find("s = a;") != std::string::npos);
    HB_EXPECT(sv.find("y = s__rw0;") != std::string::npos);
}

HB_TEST(emitter_renders_signed_cast_and_multiplying_operators)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_signed_cast_and_multiplying_operators.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign y = ($signed(a) * $signed(b));") != std::string::npos);
}

HB_TEST(emitter_renders_resize_as_sign_extension)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_resize_as_sign_extension.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign y = {{4{a[3]}}, $signed(a)};") != std::string::npos);
}

HB_TEST(emitter_renders_mod_as_a_conditional_correction)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_mod_as_a_conditional_correction.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find(" ? ") != std::string::npos); // a ternary, not an unconditional formula
    HB_EXPECT(sv.find("$signed(a) % $signed(b)") != std::string::npos);
}

HB_TEST(emitter_renders_an_array_signal_as_an_unpacked_dimension)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_an_array_signal_as_an_unpacked_dimension.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic [7:0] mem [0:15];") != std::string::npos);
}

HB_TEST(emitter_renders_a_memory_s_positional_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_memory_s_positional_initial_value.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic [3:0] mem [0:2] = '{4'b0001, 4'b0010, 4'b0100};") !=
              std::string::npos);
}

HB_TEST(emitter_renders_a_memory_s_others_initial_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_memory_s_others_initial_value.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic [3:0] mem [0:2] = '{4'b0000, 4'b0000, 4'b0000};") !=
              std::string::npos);
}

HB_TEST(emitter_renders_array_read_and_indexed_write)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_array_read_and_indexed_write.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign mem[addr] = din;") != std::string::npos);
    HB_EXPECT(sv.find("assign dout = mem[addr];") != std::string::npos);
}

HB_TEST(emitter_renders_a_record_as_a_packed_struct_in_reverse_field_order)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_record_as_a_packed_struct_in_reverse_field_order.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Reverse declaration order (see emit_record_typedef): 'data' first,
    // 'valid' last, matching GHDL's own VHDL-record bit layout, not SV's
    // own packed-struct default (first member highest).
    std::size_t data_pos = sv.find("logic [7:0] data;");
    std::size_t valid_pos = sv.find("logic valid;");
    HB_EXPECT(data_pos != std::string::npos);
    HB_EXPECT(valid_pos != std::string::npos);
    HB_EXPECT(data_pos < valid_pos);
    HB_EXPECT(sv.find("bus_t ctrl;") != std::string::npos);
}

HB_TEST(emitter_renders_record_field_read_and_write)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_record_field_read_and_write.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign ctrl.data = din;") != std::string::npos);
    HB_EXPECT(sv.find("assign dout = ctrl.data;") != std::string::npos);
}

HB_TEST(emitter_renders_a_generic_as_a_module_parameter_and_a_symbolic_width)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_generic_as_a_module_parameter_and_a_symbolic_width.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("module e #(\n") != std::string::npos);
    HB_EXPECT(sv.find("parameter int WIDTH = 8") != std::string::npos);
    HB_EXPECT(sv.find("logic [WIDTH-1:0] x") != std::string::npos);
    HB_EXPECT(sv.find("logic [WIDTH-1:0] y") != std::string::npos);
}

HB_TEST(emitter_renders_a_module_with_no_generics_exactly_as_before)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_module_with_no_generics_exactly_as_before.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("module e (\n") != std::string::npos);
    HB_EXPECT(sv.find("#(") == std::string::npos);
}

HB_TEST(emitter_renders_a_named_instantiation_with_a_generic_override)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_named_instantiation_with_a_generic_override.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("sub #(\n        .WIDTH(16)\n    ) u1 (\n") != std::string::npos);
    HB_EXPECT(sv.find(".clk(clk)") != std::string::npos);
    HB_EXPECT(sv.find(".d(din)") != std::string::npos);
    HB_EXPECT(sv.find(".q(dout)") != std::string::npos);
}

HB_TEST(emitter_renders_an_explicit_architecture_selection_exactly_like_a_plain_one)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntityWithArch, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_an_explicit_architecture_selection_exactly_like_a_plain_one.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("sub u1 (\n") != std::string::npos);
    HB_EXPECT(sv.find(".clk(clk)") != std::string::npos);
    HB_EXPECT(sv.find(".d(din)") != std::string::npos);
    HB_EXPECT(sv.find(".q(dout)") != std::string::npos);
}

HB_TEST(emitter_renders_an_instantiation_with_no_generic_map_with_no_hash_paren)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_an_instantiation_with_no_generic_map_with_no_hash_paren.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("sub u1 (\n") != std::string::npos); // no '#(' at all
    HB_EXPECT(sv.find("#(") == std::string::npos);
}

HB_TEST(emitter_connects_defaults_to_inputs_left_unconnected)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_connects_defaults_to_inputs_left_unconnected.vhd");
    lexer lex(vhdl_src, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    std::vector<const hb::vhdl::entity_decl *> decls(file.entities.begin(), file.entities.end());
    hb::vhdl::entity_registry entities = hb::vhdl::build_entity_registry(decls);
    hb::ir::module *m = hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[1],
                                        *file.architectures[1], {}, entities);
    HB_EXPECT(m != nullptr);
    std::string sv = hb::emit::emit_systemverilog(*m, "test.vhd");
    HB_EXPECT(sv.find(".a(1'b1)") != std::string::npos);
    HB_EXPECT(sv.find(".b('0)") != std::string::npos);
    HB_EXPECT(sv.find(".c(4'b1010)") != std::string::npos);
    HB_EXPECT(sv.find(".q()") != std::string::npos);
}

HB_TEST(emitter_types_a_record_constant_s_array_fields)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_types_a_record_constant_s_array_fields.vhd");
    lexer lex(vhdl_src, "test.vhd", diagnostics);
    parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    std::vector<const hb::vhdl::entity_decl *> decls(file.entities.begin(), file.entities.end());
    hb::vhdl::entity_registry entities = hb::vhdl::build_entity_registry(decls);
    hb::ir::module *m = hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[1],
                                        *file.architectures[1], {}, entities);
    HB_EXPECT(m != nullptr);
    std::string sv = hb::emit::emit_systemverilog(*m, "test.vhd");
    HB_EXPECT(sv.find("flag: '{1'b1, 1'b0, 1'b0}") != std::string::npos);
}

HB_TEST(emitter_breaks_a_long_list_into_lines)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string sv = compile_to_sv(
        read_vhdl_snippet("emitter/emitter_breaks_a_long_list_into_lines.vhd"), a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("8'b00111111") != std::string::npos); // the last value is still there
    std::size_t longest = 0;
    for (std::size_t at = 0, end = 0; at < sv.size(); at = end + 1) {
        end = std::min(sv.find('\n', at), sv.size());
        longest = std::max(longest, end - at);
    }
    HB_EXPECT(longest < 160);
}

HB_TEST(emitter_renders_an_open_port_as_an_empty_connection)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_an_open_port_as_an_empty_connection.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find(".q()") != std::string::npos);
}

HB_TEST(emitter_renders_a_default_bound_component_instance_by_its_entity_s_name)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_default_bound_component_instance_by_its_entity_s_name.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("sub u1 (\n") != std::string::npos);
}

HB_TEST(emitter_renders_a_fully_unrolled_for_generate_as_distinct_instances)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::vhdl::entity_registry entities = build_registry(kSubEntity, a, diagnostics);
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_fully_unrolled_for_generate_as_distinct_instances.vhd");
    std::string sv = compile_to_sv_with_entities(vhdl_src, entities, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("sub #(\n        .WIDTH(1)\n    ) gen1_0_u (\n") != std::string::npos);
    HB_EXPECT(sv.find("sub #(\n        .WIDTH(1)\n    ) gen1_1_u (\n") != std::string::npos);
    HB_EXPECT(sv.find(".d(din[0])") != std::string::npos);
    HB_EXPECT(sv.find(".d(din[1])") != std::string::npos);
}

HB_TEST(emitter_renders_a_generic_if_generate_as_an_sv_generate)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_generic_if_generate_as_an_sv_generate.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("if ((WIDTH > 16)) begin : gen1") != std::string::npos);
    HB_EXPECT(sv.find("end else begin : gen1") != std::string::npos);
}

HB_TEST(emitter_renders_a_block_s_contents_as_plain_flat_declarations)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_block_s_contents_as_plain_flat_declarations.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic s;") != std::string::npos);
    HB_EXPECT(sv.find("assign s = x;") != std::string::npos);
    HB_EXPECT(sv.find("assign y = s;") != std::string::npos);
    HB_EXPECT(sv.find("block") == std::string::npos); // no SV 'block'/scope keyword leaks through
}

HB_TEST(emitter_renders_a_sequential_assert_with_its_default_message)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_sequential_assert_with_its_default_message.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assert (a == 1'b1) else $error(\"Assertion violation.\");") !=
              std::string::npos);
}

HB_TEST(emitter_renders_each_severity_as_its_own_sv_system_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_each_severity_as_its_own_sv_system_function.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("$info(\"n\");") != std::string::npos);
    HB_EXPECT(sv.find("$warning(\"w\");") != std::string::npos);
    HB_EXPECT(sv.find("$error(\"e\");") != std::string::npos);
    HB_EXPECT(sv.find("$fatal(1, \"f\");") != std::string::npos);
}

HB_TEST(emitter_escapes_a_quote_in_a_report_message)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_escapes_a_quote_in_a_report_message.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Outside the macro: MSVC garbles a raw literal that a macro turns into text.
    std::string expected = R"($error("say \"hi\"");)";
    HB_EXPECT(sv.find(expected) != std::string::npos);
}

HB_TEST(emitter_renders_a_shared_variable_as_declared_storage_with_blocking_writes)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_shared_variable_as_declared_storage_with_blocking_writes.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("logic [7:0] ram [0:3] = '{8'b00000000, 8'b00000000, 8'b00000000, "
                      "8'b00000000};") != std::string::npos);
    HB_EXPECT(sv.find("ram[waddr] = wdata;") != std::string::npos); // blocking: never '<='
    HB_EXPECT(sv.find("q <= ram[raddr];") != std::string::npos);
}

HB_TEST(emitter_renders_a_function_as_a_genuinely_separate_sv_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_function_as_a_genuinely_separate_sv_function.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("function automatic logic [3:0] my_max(input logic [3:0] x, input logic "
                      "[3:0] z);") != std::string::npos);
    HB_EXPECT(sv.find("logic [3:0] r;") != std::string::npos);
    HB_EXPECT(sv.find("return r;") != std::string::npos);
    HB_EXPECT(sv.find("endfunction") != std::string::npos);
    HB_EXPECT(sv.find("assign y = my_max(p, q);") != std::string::npos);
}

HB_TEST(emitter_honors_a_custom_indent_width_and_char)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::emit::style_options style;
    style.indent_width = 2;
    style.indent_char = '\t';
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_honors_a_custom_indent_width_and_char.vhd");
    std::string sv = compile_to_sv_with_style(vhdl_src, style, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Level 1 is two tab characters now, not four spaces.
    HB_EXPECT(sv.find("\t\tinput  logic a") != std::string::npos);
    HB_EXPECT(sv.find("    input") == std::string::npos);
}

HB_TEST(emitter_defaults_to_a_four_space_indent)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_defaults_to_a_four_space_indent.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(sv.find("    input") != std::string::npos);
}

HB_TEST(emitter_renders_crlf_line_endings_when_asked_to)
{
    arena a;
    diagnostic_engine diagnostics;
    hb::emit::style_options style;
    style.crlf = true;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_crlf_line_endings_when_asked_to.vhd");
    std::string sv = compile_to_sv_with_style(vhdl_src, style, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("\r\n") != std::string::npos);
    HB_EXPECT(sv.find("endmodule\r\n") != std::string::npos);
}

// NEORV32 whole core (docs/CHECKLIST.md M4): a record-typed package
// constant renders as SV's own struct-literal syntax.
HB_TEST(emitter_renders_a_record_construct_as_an_sv_struct_literal)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_record_construct_as_an_sv_struct_literal.vhd");
    std::string sv = compile_to_sv_with_package(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("typedef struct packed {") != std::string::npos);
    HB_EXPECT(sv.find("req = '{addr: '0, stb: 1'b0};") != std::string::npos);
}

// `integer` as a real type (docs/CHECKLIST.md M4's "NEORV32 whole
// core"): a 32-bit signed vector, matching GHDL's own `integer` width.
HB_TEST(emitter_renders_an_integer_function_as_a_32_bit_signed_sv_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_an_integer_function_as_a_32_bit_signed_sv_function.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("function automatic logic signed [31:0] add_one(input logic signed "
                      "[31:0] n);") != std::string::npos);
    HB_EXPECT(sv.find("logic signed [31:0] cnt;") != std::string::npos);
}

// A `boolean` entity generic (docs/CHECKLIST.md M4's "NEORV32 whole
// core"): a real SV 'bit' parameter, not the usual 'int'.
HB_TEST(emitter_renders_a_boolean_generic_as_an_sv_bit_parameter)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_boolean_generic_as_an_sv_bit_parameter.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("parameter bit ENABLE_FOO = 1") != std::string::npos);
}

// A sequential 'for ... loop' fully unrolls, with '**' folded to a
// plain literal at each iteration (docs/CHECKLIST.md M4's "NEORV32
// whole core").
HB_TEST(emitter_renders_an_unrolled_sequential_for_loop)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_an_unrolled_sequential_for_loop.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("if (1 >= n) begin") != std::string::npos);
    HB_EXPECT(sv.find("if (8 >= n) begin") != std::string::npos);
    HB_EXPECT(sv.find("return 4;") != std::string::npos);
}

// An unconstrained vector parameter's real VHDL polymorphism becomes a
// distinct, concretely-sized SV function per width actually called
// (docs/CHECKLIST.md M4's "NEORV32 whole core").
HB_TEST(emitter_renders_each_width_specialization_as_its_own_sv_function)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_each_width_specialization_as_its_own_sv_function.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("function automatic logic or_reduce_f_8(input logic [7:0] d);") !=
              std::string::npos);
    HB_EXPECT(sv.find("function automatic logic or_reduce_f_4(input logic [3:0] d);") !=
              std::string::npos);
    HB_EXPECT(sv.find("assign y8 = or_reduce_f_8(a);") != std::string::npos);
    HB_EXPECT(sv.find("assign y4 = or_reduce_f_4(b);") != std::string::npos);
}

// A function with no unconstrained vector parameter, sized instead by a plain 'natural'
// parameter's own value (NEORV32's own 'replicate_f'): a non-constant '(others => ..)' fill
// renders as SV's sized replication operator, not the constant-only unsized literal form.
HB_TEST(emitter_renders_a_function_sized_by_a_plain_parameter_value)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_function_sized_by_a_plain_parameter_value.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("function automatic logic [7:0] replicate_f_8(") != std::string::npos);
    HB_EXPECT(sv.find("v = {8{d}};") != std::string::npos);
}

// A constant-bounded slice read as a value expression (docs/CHECKLIST.md M4's "NEORV32 whole
// core"), not an assignment target: renders as plain SV bit-select syntax, like any slice.
HB_TEST(emitter_renders_a_constant_bounded_slice_read)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_renders_a_constant_bounded_slice_read.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign y = a[7:4];") != std::string::npos);
}

// 'character'/'string' render as SV 'byte'/'string'; a string literal as an SV string literal.
// An unconstrained vector parameter's for-loop bound and a slice-read argument fold once
// specialized: NEORV32's 'to_hexchar_f' composed with 'to_hexstring_f' (the real pattern).
HB_TEST(emitter_renders_a_character_and_string_function_composition)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet(
        "emitter/emitter_renders_a_character_and_string_function_composition.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("function automatic byte to_hexchar_f(input logic [3:0] d);") !=
              std::string::npos);
    HB_EXPECT(sv.find("string hex_v = {16{\" \"}};") != std::string::npos);
    HB_EXPECT(sv.find("hex_v = \"0123456789abcdef\";") != std::string::npos);
    HB_EXPECT(sv.find("return 63;") != std::string::npos); // '?' is ASCII 63
    HB_EXPECT(sv.find("function automatic string to_hexstring_f_8(input logic [7:0] d);") !=
              std::string::npos);
    HB_EXPECT(sv.find("string v = {2{\" \"}};") != std::string::npos);
    HB_EXPECT(sv.find("to_hexchar_f(d[7:4])") != std::string::npos);
    HB_EXPECT(sv.find("to_hexchar_f(d[3:0])") != std::string::npos);
}

// A localparam follows the function it calls and precedes the signals sized by it.
HB_TEST(emitter_renders_local_constants)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_renders_local_constants.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    std::size_t function = sv.find("function automatic");
    std::size_t param = sv.find("localparam logic signed [31:0] aw_c = clog_f(DEPTH);");
    std::size_t signal = sv.find("logic [aw_c-1:0] idx;");
    HB_EXPECT(function != std::string::npos);
    HB_EXPECT(param != std::string::npos && param > function);
    HB_EXPECT(signal != std::string::npos && signal > param);
    HB_EXPECT(sv.find("assign idx = d[(aw_c + 1):2];") != std::string::npos);
}

HB_TEST(emitter_splits_a_clocked_process)
{
    arena a;
    diagnostic_engine diagnostics;
    std::vector<std::string> kept;
    std::string sv = compile_split(
        read_vhdl_snippet("emitter/emitter_splits_a_clocked_process.vhd"), a, diagnostics, kept);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(kept.empty());
    // The source already has a 'q__next', so the generated one is numbered.
    HB_EXPECT(sv.find("q__next2 = q;") != std::string::npos);
    HB_EXPECT(sv.find("t = d;") < sv.find("always_ff"));
    HB_EXPECT(sv.find("q__next2 = t;") < sv.find("always_ff"));
    HB_EXPECT(sv.find("q <= q__next2;") > sv.find("always_ff"));
    HB_EXPECT(sv.find("q <= 4'b0000;") > sv.find("always_ff"));
    HB_EXPECT(sv.find("t__next") == std::string::npos);
}

HB_TEST(emitter_leaves_a_process_with_a_moving_target_whole)
{
    arena a;
    diagnostic_engine diagnostics;
    std::vector<std::string> kept;
    std::string sv = compile_split(
        read_vhdl_snippet("emitter/emitter_leaves_a_process_with_a_moving_target_whole.vhd"), a,
        diagnostics, kept);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(kept.size() == 1);
    HB_EXPECT(sv.find("__next") == std::string::npos);
    HB_EXPECT(sv.find("always_comb") == std::string::npos);
}

HB_TEST(emitter_carries_comments_over)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src = read_vhdl_snippet("emitter/emitter_carries_comments_over.vhd");
    std::string sv = compile_with_comments(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    // Header, ports, block comment, branches and case items, in the order they come out.
    std::size_t at = 0;
    for (const char *piece : {"// Copyright line of the file\n",
                              "// What the entity does\nmodule e",
                              "W = 4  // width\n",
                              "    // clocking\n",
                              "rst,  // both\n",
                              "d,  // data in\n",
                              "// How it does it\n",
                              "1'b0;  // a constant\n",
                              "// a block comment\n",
                              "//       over two lines\n",
                              "// the register\n",
                              "// before the clock test\n",
                              "// reset first\n",
                              "begin  // active high\n",
                              "// hold on the other bit\n",
                              "else begin  // load\n",
                              "r <= d;  // the data\n",
                              "// low\n",
                              "begin  // high\n",
                              "assign q = r;  // out\n"}) {
        std::size_t found = sv.find(piece, at);
        HB_EXPECT(found != std::string::npos);
        at = found == std::string::npos ? at : found;
    }
    // A comment must not reach a SystemVerilog tool as an instruction.
    HB_EXPECT(sv.find("// (vhdl) synopsys sync_set_reset rst") != std::string::npos);
    // Without a comment table nothing is carried.
    std::string plain = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(plain.find("active high") == std::string::npos);
}

HB_TEST(emitter_reads_to_integer_from_a_declared_numeric_type)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string vhdl_src =
        read_vhdl_snippet("emitter/emitter_reads_to_integer_from_a_declared_numeric_type.vhd");
    std::string sv = compile_to_sv(vhdl_src, a, diagnostics);
    HB_EXPECT(!diagnostics.has_errors());
    HB_EXPECT(sv.find("assign x = mem[u];") != std::string::npos); // an index needs no cast
    HB_EXPECT(sv.find("(int'($signed(s)) < int'(u))") != std::string::npos);
}
