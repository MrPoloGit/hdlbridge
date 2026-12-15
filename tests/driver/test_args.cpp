// test_args.cpp - behavior: command-line parsing, including -f/-F.
// SPDX-License-Identifier: Apache-2.0
#include "driver/args.hpp"
#include "testing.hpp"

#include <filesystem>
#include <fstream>

using hb::driver::parse_arguments;
using hb::driver::target_language;

HB_TEST(args_parses_to_std_and_top_module)
{
    auto result = parse_arguments({"--to", "sv", "--std", "08", "--top-module", "top", "top.vhd"});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.to == target_language::SYSTEMVERILOG);
    HB_EXPECT(result.opts.std_name == "08");
    HB_EXPECT(result.opts.top_module == "top");
    HB_EXPECT(result.opts.inputs.size() == 1);
}

HB_TEST(args_rejects_unknown_flags)
{
    auto result = parse_arguments({"--bogus"});
    HB_EXPECT(!result.ok());
}

HB_TEST(args_rejects_unknown_to_target)
{
    auto result = parse_arguments({"--to", "cobol"});
    HB_EXPECT(!result.ok());
}

HB_TEST(args_parses_opt_and_style_key_value)
{
    auto result = parse_arguments({"--opt", "record=flatten", "--style", "indent=2"});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.conv_options.size() == 1);
    HB_EXPECT(result.opts.conv_options.front().key == "record");
    HB_EXPECT(result.opts.conv_options.front().value == "flatten");
    HB_EXPECT(result.opts.style_options.front().key == "indent");
}

HB_TEST(args_parses_attached_generic_and_include_dir)
{
    auto result = parse_arguments({"-Gwidth=8", "-I/some/dir"});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.generics.front().key == "width");
    HB_EXPECT(result.opts.generics.front().value == "8");
    HB_EXPECT(result.opts.search_dirs.front() == "/some/dir");
}

HB_TEST(args_parses_plus_define_with_and_without_value)
{
    auto result = parse_arguments({"+define+WIDTH=8", "+define+DEBUG"});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.defines.size() == 2);
    HB_EXPECT(result.opts.defines[0].key == "WIDTH");
    HB_EXPECT(result.opts.defines[0].value == "8");
    HB_EXPECT(result.opts.defines[1].key == "DEBUG");
    HB_EXPECT(result.opts.defines[1].value.empty());
}

HB_TEST(args_werror_and_wno_record_their_codes)
{
    auto result = parse_arguments({"-Werror-WIDTH", "-Wno-LATCH"});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.warn_promoted.front() == "WIDTH");
    HB_EXPECT(result.opts.warn_disabled.front() == "LATCH");
}

HB_TEST(args_dash_f_expands_file_relative_to_cwd)
{
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "hdlbridge_test_f_dir";
    std::filesystem::create_directories(dir);
    std::filesystem::path arg_file = dir / "project.f";
    {
        std::ofstream stream(arg_file);
        stream << "--to sv\ntop.vhd\n";
    }

    auto result = parse_arguments({"-f", arg_file.string()});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.to == target_language::SYSTEMVERILOG);
    HB_EXPECT(result.opts.inputs.size() == 1);
    // -f resolves relative paths against the current directory, not the
    // argument file's directory, so "top.vhd" should NOT end up under dir.
    HB_EXPECT(result.opts.inputs.front() != (dir / "top.vhd").string());

    std::filesystem::remove_all(dir);
}

HB_TEST(args_dash_F_expands_file_relative_to_its_own_directory)
{
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "hdlbridge_test_F_dir";
    std::filesystem::create_directories(dir);
    std::filesystem::path arg_file = dir / "project.f";
    {
        std::ofstream stream(arg_file);
        stream << "--to vhdl\ntop.v\n";
    }

    auto result = parse_arguments({"-F", arg_file.string()});
    HB_EXPECT(result.ok());
    HB_EXPECT(result.opts.inputs.size() == 1);
    HB_EXPECT(result.opts.inputs.front() == (dir / "top.v").lexically_normal().string());

    std::filesystem::remove_all(dir);
}
