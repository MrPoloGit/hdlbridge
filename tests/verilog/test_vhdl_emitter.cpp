// test_vhdl_emitter.cpp - behavior: VHDL text, its style keys and '--std 93'.
// SPDX-License-Identifier: Apache-2.0
#include "convert.hpp"
#include "testing.hpp"

using hb::testing::convert;

namespace
{

// Uses everything VHDL-93 lacks: a read output, 'process (all)', '?=', '?:' and reductions.
constexpr std::string_view source =
    "module m(input [3:0] a, b, output reg [3:0] y, output same, output any);\n"
    "  assign same = a == b;\n  assign any = |y;\n"
    "  always @* y = a[0] ? a : b; // if\n"
    "endmodule\n";

} // namespace

HB_TEST(test_vhdl_emitter_uses_2008_forms_by_default)
{
    auto out = convert(source);
    HB_EXPECT(out.writes("process (all)"));
    HB_EXPECT(out.writes("?="));
}

HB_TEST(test_vhdl_emitter_writes_no_2008_form_for_std_93)
{
    hb::emit::style_options style;
    style.vhdl93 = true;
    auto out = convert(source, {}, style);
    HB_EXPECT(!out.writes("(all)"));
    HB_EXPECT(!out.writes("?="));
    HB_EXPECT(out.writes("process (a, b)"));
    HB_EXPECT(out.writes("signal y_i"));
    HB_EXPECT(out.writes("y <= y_i;"));
    HB_EXPECT(out.writes("hb_or(y_i)"));
}

HB_TEST(test_vhdl_emitter_upper_cases_keywords_but_not_names_or_comments)
{
    hb::emit::style_options style;
    style.upper_keywords = true;
    auto out = convert("module m(input a, output signal_of); // the end\n"
                       "  assign signal_of = a;\nendmodule\n",
                       {}, style);
    HB_EXPECT(out.writes("ENTITY m IS"));
    HB_EXPECT(out.writes("signal_of : OUT std_logic"));
    HB_EXPECT(!out.writes("-- THE END"));
}

HB_TEST(test_vhdl_emitter_escapes_a_reserved_name)
{
    auto out = convert("module m(input signal, output y); assign y = signal; endmodule");
    HB_EXPECT(out.writes("\\signal\\ : in std_logic"));
}

HB_TEST(test_vhdl_emitter_types_a_literal_under_a_reduction)
{
    auto out = convert("module m(output y, output z); assign y = ^8'h02;\n"
                       "  assign z = |4'b0100 ? 1'b1 : 1'b0; endmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(!out.writes("(xor x\"02\")"));
    HB_EXPECT(!out.writes("(or \"0100\")"));
}

HB_TEST(test_vhdl_emitter_brackets_a_negative_right_operand)
{
    auto out = convert("module m #(parameter P = 2) (input signed [3:0] a, output signed [3:0] y,\n"
                       "                            output [7:0] z);\n"
                       "  assign y = a + 3'sb111;\n  localparam integer K = P * -3;\n"
                       "  assign z = K;\nendmodule\n");
    HB_EXPECT(!out.writes("+ -"));
    HB_EXPECT(!out.writes("* -"));
}

HB_TEST(test_vhdl_emitter_cuts_a_wide_signed_literal_by_its_low_bits)
{
    auto out = convert("module m #(parameter W = 4) (input signed [W-1:0] a,\n"
                       "                            output signed [W-1:0] y);\n"
                       "  assign y = a + 34'sh3_0000_0007;\nendmodule\n");
    HB_EXPECT(out.writes("hb_fit(signed'("));
}

// A concatenation is indexed upwards in VHDL, so its low index is its most significant bit.
HB_TEST(test_vhdl_emitter_takes_the_rightmost_bit_as_the_lowest)
{
    auto out =
        convert("module m(input a, input [3:0] b, output y); assign y = {a, b}; endmodule\n");
    HB_EXPECT(out.writes("return hb_v(hb_v'right);"));
}
