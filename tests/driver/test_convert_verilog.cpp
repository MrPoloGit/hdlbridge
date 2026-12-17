// test_convert_verilog.cpp - '-G' on a Verilog design: which module it changes, and refusals.
// SPDX-License-Identifier: Apache-2.0
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "driver/convert_verilog.hpp"
#include "testing.hpp"

namespace
{

struct run {
    std::string vhdl;
    std::string messages;
};

run convert_with(const std::vector<hb::driver::key_value> &generics, const std::string &top = {})
{
    std::filesystem::path source = std::filesystem::temp_directory_path() / "hb_test_generics.v";
    std::ofstream(source) << "module leaf #(parameter W = 2) (output [W-1:0] q);\n"
                             "  assign q = 0;\nendmodule\n"
                             "module top #(parameter W = 4) (output [W-1:0] q);\n"
                             "  leaf #(.W(W)) u (.q(q));\nendmodule\n";
    hb::driver::options opts;
    opts.inputs = {source.string()};
    opts.to = hb::driver::target_language::VHDL;
    opts.generics = generics;
    opts.top_module = top;
    hb::common::arena arena;
    hb::common::diagnostic_engine diagnostics;
    std::vector<std::pair<std::filesystem::path, std::string>> outputs;
    std::vector<hb::emit::name_mapping> names;
    hb::driver::convert_verilog(opts, {}, "out", arena, diagnostics, outputs, names);
    std::filesystem::remove(source);
    run out;
    for (const auto &[path, text] : outputs) {
        out.vhdl += text;
    }
    for (const auto &d : diagnostics.diagnostics()) {
        out.messages += d.message + "\n";
    }
    return out;
}

} // namespace

HB_TEST(test_convert_verilog_g_changes_the_default_of_the_top_module_only)
{
    run out = convert_with({{"W", "16"}});
    HB_EXPECT(out.vhdl.find("W : integer := 16") != std::string::npos);
    HB_EXPECT(out.vhdl.find("W : integer := 2") != std::string::npos);
    out = convert_with({{"W", "8"}}, "leaf");
    HB_EXPECT(out.vhdl.find("W : integer := 8") != std::string::npos);
}

HB_TEST(test_convert_verilog_g_refuses_an_unknown_name_and_a_broken_value)
{
    run unknown = convert_with({{"X", "1"}});
    HB_EXPECT(unknown.vhdl.empty());
    HB_EXPECT(unknown.messages.find("no such parameter") != std::string::npos);
    run broken = convert_with({{"W", "1+"}});
    HB_EXPECT(broken.vhdl.empty());
    HB_EXPECT(broken.messages.find("isn't a value") != std::string::npos);
}
