// test_systemverilog.cpp - what SystemVerilog becomes in Verilog-2005 and VHDL, and refusals.
// SPDX-License-Identifier: Apache-2.0
#include <string>
#include <string_view>

#include "convert.hpp"
#include "systemverilog.hpp"
#include "testing.hpp"

using hb::testing::to_verilog;
using hb::testing::to_vhdl;

HB_TEST(test_systemverilog_keeps_names_that_differ_only_in_case)
{
    auto out = to_verilog("module m(input logic clk, output logic [1:0] y);\n"
                          "  typedef enum logic [1:0] { MODE = 2'b10 } mode_e;\n"
                          "  logic [1:0] mode;\n"
                          "  always_ff @(posedge clk) mode <= MODE;\n"
                          "  assign y = mode;\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("mode <= MODE;"));
    HB_EXPECT(out.writes("assign y = mode;"));
}

HB_TEST(test_systemverilog_selects_struct_fields_and_array_elements_by_position)
{
    auto out = to_verilog("package p;\n"
                          "  typedef struct packed { logic [3:0] high; logic [3:0] low; } pair_t;\n"
                          "endpackage\n"
                          "module m(input p::pair_t a, input logic [1:0][3:0] b, input logic s,\n"
                          "         output logic [3:0] x, output logic [3:0] y);\n"
                          "  assign x = a.high;\n"
                          "  assign y = b[s];\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("assign x = a[7:4];"));
    HB_EXPECT(out.writes("+: 4]"));
}

HB_TEST(test_systemverilog_inlines_a_task_rather_than_dropping_its_call)
{
    auto out = to_verilog("module m(input logic [3:0] a, output logic [3:0] y);\n"
                          "  task automatic twice(input logic [3:0] i, output logic [3:0] o);\n"
                          "    o = i << 1;\n"
                          "  endtask\n"
                          "  always_comb twice(a, y);\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("<< "));
}

HB_TEST(test_systemverilog_compares_the_bits_above_an_inside_item)
{
    // A wildcard item narrower than a parameter-sized value leaves the upper bits compared.
    auto out =
        to_verilog("module m #(parameter int W = 8) (input logic [W-1:0] a, output logic y);\n"
                   "  assign y = a inside {8'b1???_0000};\n"
                   "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("(~"));
}

HB_TEST(test_systemverilog_leaves_a_function_argument_named_like_a_signal_alone)
{
    auto out = to_verilog("module m(input logic [3:0] a, output logic [3:0] y);\n"
                          "  function automatic logic [3:0] next(logic [3:0] a);\n"
                          "    return a + 4'd1;\n"
                          "  endfunction\n"
                          "  assign y = next(a);\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("assign y = next(a);"));
}

HB_TEST(test_systemverilog_writes_a_package_constant_into_a_parameter_default)
{
    auto out = to_verilog("package p; localparam int Depth = 5; endpackage\n"
                          "module m import p::*; #(parameter int N = Depth)\n"
                          "  (output logic [N-1:0] y);\n"
                          "  assign y = '1;\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(!out.writes("N = Depth"));
}

HB_TEST(test_systemverilog_flattens_an_array_port_only_when_asked)
{
    std::string_view source = "module m(input logic [3:0] a [2], output logic [3:0] y);\n"
                              "  assign y = a[1];\n"
                              "endmodule\n";
    HB_EXPECT(to_verilog(source).says("array-port=flatten"));
    auto out = to_verilog(source, true);
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("input  wire [7:0] a"));
    HB_EXPECT(out.writes("assign y = a[3:0];"));
}

HB_TEST(test_systemverilog_writes_a_branch_that_is_empty_at_the_default_parameters)
{
    auto out = to_verilog("module m #(parameter int G = 0) (output logic [7:0] y);\n"
                          "  if (G >= 1) begin : fine\n"
                          "    assign y[G-1:0] = '0;\n"
                          "  end else begin : coarse\n"
                          "    assign y = '1;\n"
                          "  end\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("y[(G - 1):0]"));
}

HB_TEST(test_systemverilog_compares_a_loop_bound_that_may_wrap_as_signed)
{
    auto out = to_verilog("module m #(parameter int unsigned N = 0) (output logic [7:0] y);\n"
                          "  always_comb begin\n"
                          "    y = '0;\n"
                          "    for (int unsigned i = 0; i < N; i++) y[i] = 1'b1;\n"
                          "  end\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("<= $signed("));
}

HB_TEST(test_systemverilog_writes_a_parameter_range_in_terms_of_the_parameter)
{
    auto out = to_verilog("module m #(parameter int W = 8, parameter logic [W-1:0] Init = '0)\n"
                          "  (output logic [W-1:0] y);\n"
                          "  assign y = Init;\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("parameter [(W - 1):0] Init"));
}

HB_TEST(test_systemverilog_reuses_a_name_in_sibling_generate_blocks)
{
    auto out = to_verilog("module m(input logic clk, input logic [3:0] d, output logic [3:0] q);\n"
                          "  for (genvar i = 0; i < 2; i++) begin : low\n"
                          "    logic hold;\n"
                          "    always_ff @(posedge clk) hold <= d[i];\n"
                          "    assign q[i] = hold;\n"
                          "  end\n"
                          "  for (genvar i = 2; i < 4; i++) begin : high\n"
                          "    logic hold;\n"
                          "    always_ff @(posedge clk) hold <= ~d[i];\n"
                          "    assign q[i] = hold;\n"
                          "  end\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(!out.writes("hold2"));
}

HB_TEST(test_systemverilog_keeps_a_branch_that_a_genvar_condition_may_take)
{
    // The 'else' is empty-handed only in the first iteration, which takes the other branch.
    auto out = to_verilog("module m #(parameter int G = 0) (input logic [7:0] d,\n"
                          "  output logic [7:0] y);\n"
                          "  for (genvar b = 0; b < 8; b++) begin : bits\n"
                          "    if (b == 0) begin : first\n"
                          "      assign y[b] = 1'b0;\n"
                          "    end else begin : rest\n"
                          "      if (G == 0) begin : plain\n"
                          "        assign y[b] = &d[b-1:0];\n"
                          "      end else begin : grained\n"
                          "        assign y[b] = &d[b-1:G];\n"
                          "      end\n"
                          "    end\n"
                          "  end\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(!out.writes("hb_error_"));
}

HB_TEST(test_systemverilog_tells_two_calls_of_a_constant_function_apart)
{
    auto out = to_verilog("package p;\n"
                          "  function automatic int bits(int value);\n"
                          "    return (value == 1) ? 1 : $clog2(value);\n"
                          "  endfunction\n"
                          "endpackage\n"
                          "module m #(parameter int D = 4) (input logic [p::bits(D+1)-1:0] a,\n"
                          "  output logic [p::bits(D)-1:0] y);\n"
                          "  assign y = a[p::bits(D)-1:0];\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("$clog2(D))"));
    HB_EXPECT(out.writes("$clog2((D + 1))"));
}

HB_TEST(test_systemverilog_refuses_a_constant_that_names_itself)
{
    auto out = to_verilog("module m #(localparam int A = A + 1, parameter int P = A)\n"
                          "  (output logic y);\n"
                          "  assign y = 1'b0;\n"
                          "endmodule\n");
    HB_EXPECT(out.says("'A' isn't a constant"));
}

HB_TEST(test_systemverilog_refuses_types_nested_without_end)
{
    std::string source = "module m;\n";
    for (int i = 0; i < 5000; ++i) {
        source += "struct packed { ";
    }
    HB_EXPECT(to_verilog(source).says("nested too deeply"));
}

HB_TEST(test_systemverilog_takes_bits_of_a_genvar_without_concatenating_it)
{
    auto out = to_verilog("module m(input logic [3:0] d, output logic [3:0] y);\n"
                          "  for (genvar i = 0; i < 4; i++) begin : g\n"
                          "    assign y[i] = ^{i[1:0], d} ^ (d == 4'(i));\n"
                          "  end\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(!out.writes("{1{"));
}

HB_TEST(test_systemverilog_names_no_body_constant_in_the_header)
{
    auto out = to_verilog("module m #(parameter int D = 8, localparam int I = $clog2(D),\n"
                          "  parameter logic [D*I-1:0] P = '0) (output logic [D*I-1:0] y);\n"
                          "  assign y = P;\n"
                          "endmodule\n");
    HB_EXPECT(out.messages.empty());
    std::string header = out.text.substr(0, out.text.find(");\n"));
    HB_EXPECT(header.find("* I") == std::string::npos);
    HB_EXPECT(header.find("$clog2(D)") != std::string::npos);
}

HB_TEST(test_systemverilog_to_vhdl_sizes_a_generic_by_the_one_it_names)
{
    std::string_view source = "module m #(parameter int W = 8, parameter logic [W-1:0] Init = '0)\n"
                              "  (output logic [W-1:0] y);\n"
                              "  assign y = Init;\n"
                              "endmodule\n";
    auto out = to_vhdl(source);
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("Init : std_logic_vector(W - 1 downto 0)"));
    HB_EXPECT(to_vhdl(source, true).says("VHDL-93 can't size 'Init'"));
}

HB_TEST(test_systemverilog_to_vhdl_keeps_each_generate_arm_its_own_label)
{
    auto out = to_vhdl("module m #(parameter bit B = 0) (input logic a, output logic y);\n"
                       "  if (B) begin : g_high\n"
                       "    logic t;\n"
                       "    assign t = a;\n"
                       "    assign y = t;\n"
                       "  end else begin : g_low\n"
                       "    logic [1:0] t;\n"
                       "    assign t = {a, a};\n"
                       "    assign y = t[1];\n"
                       "  end\n"
                       "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("B : std_logic := '0'"));
    HB_EXPECT(out.writes("g_high : if B = '1' generate"));
    HB_EXPECT(out.writes("g_low : if not (B = '1') generate"));
    HB_EXPECT(out.writes("signal t : std_logic;"));
    HB_EXPECT(out.writes("signal t : std_logic_vector(1 downto 0);"));
}

HB_TEST(test_systemverilog_to_vhdl_says_the_base_of_a_moving_slice_once)
{
    auto out = to_vhdl("module m(input logic clk, input logic [1:0] s, input logic [3:0] d,\n"
                       "         output logic [15:0] q, output logic [3:0] y);\n"
                       "  always_ff @(posedge clk) q[s*4+:4] <= d;\n"
                       "  assign y = q[s*4+:4];\n"
                       "endmodule\n");
    HB_EXPECT(out.writes("y <= hb_part(q, "));
    HB_EXPECT(out.writes("for hb_k in 0 to 4 - 1 loop"));
}

HB_TEST(test_systemverilog_to_vhdl_puts_what_an_entity_calls_in_a_package)
{
    auto out = to_vhdl("module m #(parameter int D = 8) (output logic [$clog2(D)-1:0] y);\n"
                       "  assign y = '0;\n"
                       "endmodule\n");
    HB_EXPECT(out.messages.empty());
    HB_EXPECT(out.writes("package m_helpers is"));
    HB_EXPECT(out.writes("use work.m_helpers.all;"));
}

// Verilog to SystemVerilog, where a wrong sign or a lost starting value would go unnoticed.
HB_TEST(test_upgrade_keeps_what_each_shift_fills_with)
{
    std::string out = hb::testing::upgrade(
        "module m(input signed [3:0] s, input [3:0] u, output [3:0] a, b, c, d);\n"
        "  assign a = s >> 1;\n  assign b = $signed(u) >>> 1;\n"
        "  assign c = $unsigned(s >>> 1) + u;\n  assign d = $unsigned(s) < $unsigned(s);\n"
        "endmodule\n");
    HB_EXPECT(out.find("a = (s >> ") != std::string::npos);
    HB_EXPECT(out.find("($signed(u) >>> ") != std::string::npos);
    HB_EXPECT(out.find("$unsigned((s >>> ") != std::string::npos);
    HB_EXPECT(out.find("($unsigned(s) < s)") != std::string::npos);
}

HB_TEST(test_upgrade_keeps_starting_values_and_drives_inouts_from_nets)
{
    std::string out = hb::testing::upgrade(
        "module p(inout io); assign io = 1'bz; endmodule\n"
        "module m(input c, output reg q = 1'b1);\n  reg [3:0] ram [0:3];\n  wire w;\n"
        "  initial ram[2] = 4'd7;\n  always @(posedge c) q <= ram[0][0];\n  p u(.io(w));\n"
        "endmodule\n");
    HB_EXPECT(out.find("output logic q = 1'b1") != std::string::npos);
    HB_EXPECT(out.find("ram [0:3] = '{2: 4'b0111, default: 'x};") != std::string::npos);
    HB_EXPECT(out.find("wire logic w;") != std::string::npos);
    HB_EXPECT(out.find("always_ff @(posedge c)") != std::string::npos);
}

HB_TEST(test_upgrade_makes_an_enum_only_of_a_signal_that_holds_nothing_but_constants)
{
    std::string out = hb::testing::upgrade(
        "module m(input c, input g, output o);\n  localparam A = 0, B = 1, C = 2;\n"
        "  localparam [1:0] LOW = 1, HIGH = 2;\n  reg [1:0] s = A, n, counted, peeked;\n"
        "  always @(posedge c) s <= g ? B : C;\n  always @* case (s) A: n = LOW; default: n = HIGH;"
        " endcase\n  always @(posedge c) counted <= g ? LOW : counted + 1'b1;\n"
        "  always @(posedge c) peeked <= g ? LOW : HIGH;\n"
        "  assign o = peeked[0] ^ (n == HIGH);\nendmodule\n");
    HB_EXPECT(out.find("typedef enum logic [1:0] {A = 2'b00, B = 2'b01, C = 2'b10} s_t;") !=
              std::string::npos);
    HB_EXPECT(out.find("s_t s = A;") != std::string::npos);
    HB_EXPECT(out.find("s <= s_t'(g ? B : C);") != std::string::npos);
    HB_EXPECT(out.find("logic [1:0] counted;") != std::string::npos);
    HB_EXPECT(out.find("logic [1:0] peeked;") != std::string::npos);
    HB_EXPECT(out.find("logic [1:0] n;") != std::string::npos); // LOW and HIGH also reach 'peeked'
}

HB_TEST(test_upgrade_says_unique_only_where_one_branch_is_bound_to_match)
{
    auto converted = [](std::string_view items) {
        return hb::testing::upgrade(std::string("module m(input [1:0] s, output reg y);\n"
                                                "  always @* begin y = 0; case (s) ") +
                                    std::string(items) + " endcase end\nendmodule\n");
    };
    auto is_unique = [&](std::string_view items) {
        return converted(items).find("unique case") != std::string::npos;
    };
    HB_EXPECT(is_unique("0: y = 1; 1: y = 0; default: y = 1;"));
    HB_EXPECT(is_unique("0: y = 1; 1: y = 0; 2: y = 1; 3: y = 0;"));
    HB_EXPECT(!is_unique("0: y = 1; 1: y = 0;"));                    // nothing may match
    HB_EXPECT(!is_unique("0, 1: y = 1; 1: y = 0; default: y = 1;")); // two may
}
