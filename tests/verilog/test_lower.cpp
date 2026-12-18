// test_lower.cpp - behavior: what Verilog constructs become, and what is refused.
// SPDX-License-Identifier: Apache-2.0
#include <filesystem>
#include <fstream>
#include <string>

#include "convert.hpp"
#include "testing.hpp"

using hb::testing::convert;
using hb::verilog::initial_style;
using hb::verilog::lower_options;
using hb::verilog::task_style;

namespace
{

constexpr std::string_view task_source =
    "module m(input [3:0] a, output reg [3:0] y);\n"
    "  task twice; input [3:0] i; output [3:0] o; o = i << 1; endtask\n"
    "  always @* twice(a, y);\n"
    "endmodule\n";

std::string full_case_source(std::string_view event, std::string_view assign)
{
    return "module m(input clk, input [1:0] s, output reg y);\n  always " + std::string(event) +
           "\n    (* full_case *) case (s)\n      0: y " + std::string(assign) +
           " 1'b0;\n      1: y " + std::string(assign) + " 1'b1;\n    endcase\nendmodule\n";
}

std::string casez_source(std::string_view first, std::string_view second)
{
    return "module m(input [2:0] s, output reg y);\n  always @*\n    casez (s)\n      " +
           std::string(first) + ": y = 1;\n      " + std::string(second) +
           ": y = 0;\n      default: y = 0;\n    endcase\nendmodule\n";
}

} // namespace

HB_TEST(test_lower_makes_a_task_a_procedure_of_its_process)
{
    auto out = convert(task_source);
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("procedure twice ("));
    HB_EXPECT(out.writes("twice(unsigned(a), twice_o_arg);"));
}

HB_TEST(test_lower_inlines_a_task_when_asked_to)
{
    lower_options options;
    options.tasks = task_style::INLINE;
    auto out = convert(task_source, options);
    HB_EXPECT(!out.has_error());
    HB_EXPECT(!out.writes("procedure"));
    options.tasks = task_style::ERROR;
    HB_EXPECT(convert(task_source, options).says("task=error"));
}

HB_TEST(test_lower_takes_the_last_item_of_a_combinational_full_case)
{
    auto out = convert(full_case_source("@*", "="));
    HB_EXPECT(!out.has_error());
    HB_EXPECT(!out.says("LATCH"));
    HB_EXPECT(out.says("full_case"));
}

HB_TEST(test_lower_leaves_a_clocked_full_case_holding)
{
    auto out = convert(full_case_source("@(posedge clk)", "<="));
    HB_EXPECT(!out.has_error());
    HB_EXPECT(!out.says("full_case"));
    HB_EXPECT(out.writes("when others =>\n                    null;"));
}

HB_TEST(test_lower_writes_disjoint_casez_items_as_a_matching_case)
{
    auto out = convert(casez_source("3'b1??", "3'b01?"));
    HB_EXPECT(out.writes("case? s is"));
    HB_EXPECT(out.writes("when \"1--\" =>"));
}

HB_TEST(test_lower_keeps_the_order_of_overlapping_casez_items)
{
    auto out = convert(casez_source("3'b1??", "3'b?1?"));
    HB_EXPECT(!out.writes("case?"));
    HB_EXPECT(out.writes("elsif"));
    lower_options options;
    options.matching_case = false;
    HB_EXPECT(!convert(casez_source("3'b1??", "3'b01?"), options).writes("case?"));
}

HB_TEST(test_lower_keeps_a_parameter_in_a_loop_that_steps_by_two)
{
    auto out = convert("module m #(parameter W = 8) (input [W-1:0] a, output reg [W-1:0] y);\n"
                       "  integer i;\n  always @* begin\n    y = a;\n"
                       "    for (i = 0; i < W; i = i + 2) y[i] = ~a[i];\n  end\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(!out.says("UNROLL"));
    HB_EXPECT(out.writes("for i_step in 0 to"));
}

HB_TEST(test_lower_sizes_a_concatenated_target_with_the_parameter)
{
    auto out = convert("module m #(parameter W = 4) (input [W:0] a, output [W-1:0] y, output c);\n"
                       "  assign {c, y} = a;\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("WIDTH") == false);
    HB_EXPECT(out.writes("(W - 1 downto 0)"));
}

HB_TEST(test_lower_evaluates_a_constant_concatenation)
{
    auto out = convert("module m(output [7:0] y);\n"
                       "  localparam [7:0] K = {4'h3, {2{2'b01}}};\n  assign y = K;\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("\"0011\" & std_logic_vector'(\"01\" & \"01\")"));
}

HB_TEST(test_lower_reads_a_string_as_a_number)
{
    auto out = convert("module m(output [15:0] y); assign y = \"AB\"; endmodule\n");
    HB_EXPECT(out.writes("x\"4142\""));
}

HB_TEST(test_lower_allows_drivers_in_alternative_generate_arms)
{
    auto out = convert("module m #(parameter P = 1) (input a, output y);\n"
                       "  generate if (P) assign y = a; else assign y = ~a; endgenerate\n"
                       "endmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("else generate"));
}

HB_TEST(test_lower_rejects_two_drivers_inside_or_beside_a_generate)
{
    auto inside = convert("module m #(parameter P = 1) (input a, output y);\n"
                          "  generate if (P) begin assign y = a; assign y = ~a; end endgenerate\n"
                          "endmodule\n");
    HB_EXPECT(inside.says("driven from more than one place"));
    auto beside = convert("module m #(parameter P = 1) (input a, output reg y);\n"
                          "  generate if (P) always @* y = a; endgenerate\n"
                          "  always @* y = ~a;\nendmodule\n");
    HB_EXPECT(beside.says("driven from more than one place"));
}

HB_TEST(test_lower_turns_a_case_generate_into_an_if_generate)
{
    auto out = convert("module m #(parameter P = 2) (input a, output y);\n"
                       "  generate case (P)\n    1, 2: assign y = a;\n    default: assign y = ~a;\n"
                       "  endcase endgenerate\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("if (P = 1) or (P = 2) generate"));
}

HB_TEST(test_lower_writes_while_and_repeat_as_loops)
{
    auto out = convert("module m(input [3:0] a, output reg [3:0] y);\n  integer i;\n"
                       "  always @* begin\n    y = 0; i = 0;\n"
                       "    while (i < 4) begin y = y + a[i]; i = i + 1; end\n"
                       "    repeat (2) y = y + 1;\n  end\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("while "));
    HB_EXPECT(out.writes("for turn in 1 to 2 loop"));
}

HB_TEST(test_lower_keeps_an_inout_port)
{
    constexpr std::string_view source = "module m(input en, input d, inout pad, output q);\n"
                                        "  assign pad = en ? d : 1'bz;\n  assign q = pad;\n"
                                        "endmodule\n";
    auto out = convert(source);
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("pad : inout std_logic"));
    HB_EXPECT(out.writes("'Z'"));
    lower_options options;
    options.error_on_inout = true;
    HB_EXPECT(convert(source, options).says("inout=error"));
}

HB_TEST(test_lower_refuses_what_an_option_forbids)
{
    lower_options options;
    options.declare_implicit = false;
    HB_EXPECT(convert("module m(input a, output y); assign w = a; assign y = w; endmodule", options)
                  .has_error());
    options = {};
    options.error_on_latch = true;
    HB_EXPECT(
        convert("module m(input e, d, output reg q); always @* if (e) q = d; endmodule", options)
            .says("latch=error"));
    options = {};
    options.error_on_system_task = true;
    HB_EXPECT(convert("module m(input c); always @(posedge c) $display(\"x\"); endmodule", options)
                  .says("sys-task=error"));
}

HB_TEST(test_lower_drops_or_refuses_initial_values_when_asked)
{
    constexpr std::string_view source = "module m(output reg q); initial q = 1; endmodule";
    HB_EXPECT(convert(source).writes(":= '1'"));
    lower_options options;
    options.initial = initial_style::DROP;
    HB_EXPECT(!convert(source, options).writes(":= '1'"));
    options.initial = initial_style::ERROR;
    HB_EXPECT(convert(source, options).says("initial=error"));
}

HB_TEST(test_lower_refuses_a_delay)
{
    auto out = convert("module m(output reg q); always begin #5 q = ~q; end endmodule");
    HB_EXPECT(out.has_error());
    HB_EXPECT(out.vhdl.empty());
}

HB_TEST(test_lower_rejects_an_output_connected_to_an_expression)
{
    auto out =
        convert("module c(output y); assign y = 1; endmodule\n"
                "module m(input a, output z); wire w; c u (.y(~w)); assign z = a; endmodule\n");
    HB_EXPECT(out.says("can't be assigned to"));
}

HB_TEST(test_lower_zero_extends_a_literal_into_a_parameter_width)
{
    auto out =
        convert("module m #(parameter W = 4) (output [W-1:0] a, b, c);\n"
                "  assign a = 1'b1;\n  assign b = 4'b1111;\n  assign c = 1'bx;\nendmodule\n");
    HB_EXPECT(out.writes("a <= std_logic_vector(to_unsigned(1, W));"));
    HB_EXPECT(out.writes("b <= std_logic_vector(to_unsigned(15, W));"));
    HB_EXPECT(out.writes("resize(unsigned'(\"0X\"), W)"));
}

HB_TEST(test_lower_widens_x_only_as_far_as_a_literal_is_sized)
{
    auto out = convert("module m(output [3:0] a, b); assign a = 1'bx; assign b = 'bz; endmodule\n");
    HB_EXPECT(out.writes("\"000X\""));
    HB_EXPECT(out.writes("\"ZZZZ\""));
}

HB_TEST(test_lower_gives_each_block_variable_a_name_of_its_own)
{
    auto out = convert("module m(input [3:0] a, output reg [3:0] y, z);\n"
                       "  wire one_t = a[0];\n"
                       "  always @* begin : one reg [3:0] t; t = ~a; y = t; end\n"
                       "  always @* begin : two reg [3:0] t; t = a; z = t; end\n"
                       "endmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("signal one_t_2 :")); // 'one_t' is taken
    HB_EXPECT(out.writes("signal two_t :"));
}

HB_TEST(test_lower_needs_a_named_block_for_a_variable)
{
    auto out = convert("module m(input a, output reg y);\n"
                       "  always @* begin reg t; t = a; y = t; end\nendmodule\n");
    HB_EXPECT(out.says("needs a name"));
}

HB_TEST(test_lower_cuts_a_constant_to_its_range)
{
    auto out = convert("module m(output y); localparam [3:0] K = 20; wire [K:0] x = 0;\n"
                       "  assign y = x[0]; endmodule\n");
    HB_EXPECT(out.writes("signal x : std_logic_vector(4 downto 0)"));
}

HB_TEST(test_lower_checks_a_cut_constant_used_as_a_width)
{
    auto out = convert("module m #(parameter P = 3) (output y);\n"
                       "  localparam [3:0] K = P + 1; wire [K:0] x = 0; assign y = x[0];\n"
                       "endmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("< 16"));
}

HB_TEST(test_lower_declares_a_generate_constant_in_its_block)
{
    auto out = convert("module m #(parameter P = 1) (input [3:0] a, output [3:0] y);\n"
                       "  genvar i;\n  generate for (i = 0; i < 4; i = i + 1) begin : g\n"
                       "    localparam FROM = 3 - i; assign y[i] = a[FROM];\n"
                       "  end endgenerate\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("constant FROM : integer := 3 - i;"));
    HB_EXPECT(out.writes("a(FROM)"));
}

HB_TEST(test_lower_refuses_a_parameter_in_a_generate_block)
{
    auto out = convert("module m(output y);\n"
                       "  generate if (1) begin parameter P = 1; assign y = P; end endgenerate\n"
                       "endmodule\n");
    HB_EXPECT(out.says("use 'localparam'"));
}

HB_TEST(test_lower_refuses_a_dependent_default_for_vhdl93)
{
    constexpr std::string_view source =
        "module m #(parameter A = 4, parameter B = A * 2) (output [B-1:0] y);\n"
        "  assign y = 0;\nendmodule\n";
    lower_options options;
    options.is_vhdl93 = true;
    HB_EXPECT(convert(source, options).says("VHDL-93 can't give 'B'"));
    HB_EXPECT(!convert(source).has_error());
}

HB_TEST(test_lower_reads_binary_memory_words_and_addresses)
{
    std::filesystem::path words = std::filesystem::temp_directory_path() / "hb_test_words.bin";
    std::ofstream(words) << "10x0\n@3\n000z\n";
    auto out = convert("module m(input [1:0] a, output [3:0] q);\n  reg [3:0] r [0:3];\n"
                       "  initial $readmemb(\"" +
                       words.generic_string() + "\", r);\n  assign q = r[a];\nendmodule\n");
    std::filesystem::remove(words);
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("(\"10X0\", (others => 'U'), (others => 'U'), \"000Z\")"));
}
