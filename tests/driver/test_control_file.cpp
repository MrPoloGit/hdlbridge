// test_control_file.cpp - behavior: parsing .hbc directives.
// SPDX-License-Identifier: Apache-2.0
#include "driver/control_file.hpp"
#include "driver/options_catalog.hpp"
#include "testing.hpp"

#include <filesystem>
#include <fstream>

using hb::driver::control_directive;
using hb::driver::parse_control_file;

namespace
{

std::filesystem::path write_hbc(const std::string &content)
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "hdlbridge_test.hbc";
    std::ofstream stream(path);
    stream << content;
    return path;
}

} // namespace

HB_TEST(control_file_parses_set_opt_with_scope)
{
    std::filesystem::path path = write_hbc("set -opt record -value flatten -unit \"bus_bridge\"\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(result.ok());
    HB_EXPECT(result.directives.size() == 1);
    const control_directive &d = result.directives.front();
    HB_EXPECT(d.type == control_directive::kind::SET_OPT);
    HB_EXPECT(d.name == "record");
    HB_EXPECT(d.value == "flatten");
    HB_EXPECT(d.unit == "bus_bridge");
    std::filesystem::remove(path);
}

HB_TEST(control_file_parses_set_style_with_file_glob)
{
    std::filesystem::path path =
        write_hbc("set -style indent -value 2 -file \"rtl/legacy/*.vhd\"\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(result.ok());
    const control_directive &d = result.directives.front();
    HB_EXPECT(d.type == control_directive::kind::SET_STYLE);
    HB_EXPECT(d.name == "indent");
    HB_EXPECT(d.value == "2");
    HB_EXPECT(d.file_glob == "rtl/legacy/*.vhd");
    std::filesystem::remove(path);
}

HB_TEST(control_file_parses_warn_off_with_line_range)
{
    std::filesystem::path path =
        write_hbc("warn_off -code WIDTH -file \"rtl/legacy.vhd\" -lines 40-62\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(result.ok());
    const control_directive &d = result.directives.front();
    HB_EXPECT(d.type == control_directive::kind::WARN_OFF);
    HB_EXPECT(d.name == "WIDTH");
    HB_EXPECT(d.line_range == "40-62");
    std::filesystem::remove(path);
}

HB_TEST(control_file_lint_off_is_an_alias_for_warn_off)
{
    std::filesystem::path path = write_hbc("lint_off -rule LATCH\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(result.ok());
    HB_EXPECT(result.directives.front().type == control_directive::kind::WARN_OFF);
    HB_EXPECT(result.directives.front().name == "LATCH");
    std::filesystem::remove(path);
}

HB_TEST(control_file_skips_blank_and_comment_lines)
{
    std::filesystem::path path = write_hbc("\n# a comment\nwarn_off -code WIDTH\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(result.ok());
    HB_EXPECT(result.directives.size() == 1);
    std::filesystem::remove(path);
}

HB_TEST(control_file_reports_unknown_directive)
{
    std::filesystem::path path = write_hbc("frobnicate -x 1\n");
    auto result = parse_control_file(path.string());
    HB_EXPECT(!result.ok());
    std::filesystem::remove(path);
}

HB_TEST(control_file_reports_missing_file)
{
    auto result = parse_control_file("/no/such/hdlbridge-test.hbc");
    HB_EXPECT(!result.ok());
}

HB_TEST(control_file_refuses_what_it_would_have_to_guess_at)
{
    for (const char *line :
         {"warn_off -code WIDTH -files a.v\n", "warn_off -code WIDTH -unit top\n",
          "warn_off -code WIDTH -lines 9-3\n", "warn_off -code WIDTH -lines all\n",
          "warn_off -code\n", "warn_off -code A -code B\n", "set -opt latch -value keep -lines 3\n",
          "set -opt latch -style indent -value 2\n", "warn_off -code WIDTH -file \"a.v\n"}) {
        std::filesystem::path path = write_hbc(line);
        auto result = parse_control_file(path.string());
        HB_EXPECT(!result.ok());
        HB_EXPECT(result.directives.empty());
        std::filesystem::remove(path);
    }
}

HB_TEST(control_file_settings_go_after_the_command_line_and_win)
{
    std::filesystem::path path = write_hbc("set -opt assert -value keep  # trailing comment\n"
                                           "set -style indent -value 2\n"
                                           "warn_off -code LATCH -file a.v -lines 7\n");
    hb::driver::options opts;
    opts.control_files = {path.string()};
    opts.conv_options = {{"assert", "drop"}};
    opts.style_options = {{"indent", "8"}};
    std::vector<std::string> errors;
    auto off = hb::driver::apply_control_files(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(off.size() == 1 && off.front().first_line == 7 && off.front().last_line == 7);
    auto settings = hb::driver::resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(!settings.drop_asserts);
    HB_EXPECT(settings.indent_width == 2);
    std::filesystem::remove(path);
}

HB_TEST(control_file_refuses_a_scoped_set_and_names_the_line_of_a_bad_one)
{
    std::filesystem::path path = write_hbc("set -opt latch -value keep -unit top\n"
                                           "set -style indent -value 2 -file a.v\n"
                                           "set -opt nonsense -value 1\n");
    hb::driver::options opts;
    opts.control_files = {path.string()};
    std::vector<std::string> errors;
    static_cast<void>(hb::driver::apply_control_files(opts, errors));
    HB_EXPECT(errors.size() == 3);
    HB_EXPECT(errors.size() == 3 && errors[2].find(".hbc:3: ") != std::string::npos);
    std::filesystem::remove(path);
}
