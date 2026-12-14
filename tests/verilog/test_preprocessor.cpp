// test_preprocessor.cpp - behavior: macros and conditionals ahead of parsing.
// SPDX-License-Identifier: Apache-2.0
#include "convert.hpp"
#include "testing.hpp"

using hb::testing::convert;

HB_TEST(test_preprocessor_expands_a_macro_with_arguments)
{
    auto out = convert("`define ADD(a, b) ((a) + (b))\n"
                       "module m(input [3:0] x, output [3:0] y);\n"
                       "  assign y = `ADD(x, 4'd1);\n"
                       "endmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("unsigned(x) + 1"));
}

HB_TEST(test_preprocessor_skips_an_inactive_branch)
{
    auto out = convert("module m(input a, output y);\n"
                       "`ifdef NOT_DEFINED\n  this is not Verilog\n`else\n  assign y = a;\n"
                       "`endif\nendmodule\n");
    HB_EXPECT(!out.has_error());
    HB_EXPECT(out.writes("y <= a;"));
}

HB_TEST(test_preprocessor_stops_a_macro_that_expands_into_itself)
{
    auto out = convert("`define A `A\nmodule m; wire w = `A; endmodule\n");
    HB_EXPECT(out.says("expands into itself"));
}

HB_TEST(test_preprocessor_limits_exponential_expansion)
{
    std::string source = "`define m0 x\n";
    for (int i = 1; i < 40; ++i) {
        std::string lower = "`m" + std::to_string(i - 1);
        source += "`define m" + std::to_string(i) + " " + lower + " " + lower + "\n";
    }
    auto out = convert(source + "module m; wire w = `m39; endmodule\n");
    HB_EXPECT(out.says("too much text"));
}
