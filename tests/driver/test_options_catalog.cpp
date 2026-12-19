// test_options_catalog.cpp - behavior: validating and resolving
// --opt/--style/--style-preset against docs/PLAN.md section 5.
// SPDX-License-Identifier: Apache-2.0
#include "driver/options_catalog.hpp"
#include "testing.hpp"

using hb::driver::key_value;
using hb::driver::options;
using hb::driver::resolve_options;

HB_TEST(options_catalog_accepts_an_empty_options_list)
{
    options opts;
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
}

HB_TEST(options_catalog_rejects_an_unknown_opt_key)
{
    options opts;
    opts.conv_options.push_back({"bogus-option", "x"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_rejects_an_unknown_value_for_a_known_opt_key)
{
    options opts;
    opts.conv_options.push_back({"record", "bogus-value"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_accepts_a_known_opt_keys_implemented_default_silently)
{
    options opts;
    opts.conv_options.push_back({"record", "packed"});
    opts.conv_options.push_back({"keyword-name", "escape"});
    opts.conv_options.push_back({"nine-value", "map"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
}

HB_TEST(options_catalog_rejects_a_documented_but_not_yet_implemented_value)
{
    // 'record=flatten' is real docs/PLAN.md syntax, but this project
    // only emits packed structs so far.
    options opts;
    opts.conv_options.push_back({"record", "flatten"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_resolves_multi_arch_error)
{
    options opts;
    opts.conv_options.push_back({"multi-arch", "error"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.multi_arch_error);
}

HB_TEST(options_catalog_rejects_multi_arch_all_as_not_implemented)
{
    options opts;
    opts.conv_options.push_back({"multi-arch", "all"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_resolves_assert_drop)
{
    options opts;
    opts.conv_options.push_back({"assert", "drop"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.drop_asserts);
}

HB_TEST(options_catalog_rejects_assert_translate_as_not_implemented)
{
    options opts;
    opts.conv_options.push_back({"assert", "translate"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_resolves_init_value_drop)
{
    options opts;
    opts.conv_options.push_back({"init-value", "drop"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.drop_init_values);
}

HB_TEST(options_catalog_resolves_comments_strip)
{
    options opts;
    opts.style_options.push_back({"comments", "strip"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.strip_comments);
}

HB_TEST(options_catalog_resolves_clocked_process_split)
{
    options opts;
    opts.conv_options.push_back({"clocked-process", "split"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.split_clocked);
}

HB_TEST(options_catalog_rejects_an_unknown_style_key)
{
    options opts;
    opts.style_options.push_back({"bogus-style", "x"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_rejects_a_not_yet_implemented_style_value)
{
    // 'align=on' is real docs/PLAN.md syntax, but no column alignment exists yet.
    options opts;
    opts.style_options.push_back({"align", "on"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_accepts_the_style_catalogs_own_actual_default_silently)
{
    options opts;
    opts.style_options.push_back({"comments", "strip"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
}

HB_TEST(options_catalog_resolves_indent_width_and_char)
{
    options opts;
    opts.style_options.push_back({"indent", "2"});
    opts.style_options.push_back({"indent-char", "tab"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.indent_width == 2);
    HB_EXPECT(settings.indent_char == '\t');
}

HB_TEST(options_catalog_rejects_an_out_of_range_indent_width)
{
    options opts;
    opts.style_options.push_back({"indent", "9"});
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(options_catalog_resolves_line_ending_crlf)
{
    options opts;
    opts.style_options.push_back({"line-ending", "crlf"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.crlf);
}

HB_TEST(options_catalog_accepts_line_width_zero_but_rejects_a_nonzero_width)
{
    options zero_opts;
    zero_opts.style_options.push_back({"line-width", "0"});
    std::vector<std::string> zero_errors;
    resolve_options(zero_opts, zero_errors);
    HB_EXPECT(zero_errors.empty());

    options nonzero_opts;
    nonzero_opts.style_options.push_back({"line-width", "100"});
    std::vector<std::string> nonzero_errors;
    resolve_options(nonzero_opts, nonzero_errors);
    HB_EXPECT(nonzero_errors.size() == 1);
}

HB_TEST(options_catalog_style_preset_compact_narrows_default_indent)
{
    options opts;
    opts.style_preset = "compact";
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.indent_width == 2);
}

HB_TEST(options_catalog_an_explicit_indent_overrides_the_compact_preset)
{
    options opts;
    opts.style_preset = "compact";
    opts.style_options.push_back({"indent", "8"});
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.indent_width == 8);
}

HB_TEST(options_catalog_rejects_an_unknown_style_preset)
{
    options opts;
    opts.style_preset = "bogus-preset";
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 1);
}

HB_TEST(test_options_catalog_resolves_verilog_choices_for_vhdl_output)
{
    options opts;
    opts.to = hb::driver::target_language::VHDL;
    opts.conv_options = {{"task", "inline"}, {"wildcard-case", "if"}, {"latch", "error"}};
    opts.style_options = {{"keyword-case", "upper"}};
    std::vector<std::string> errors;
    hb::driver::resolved_settings settings = resolve_options(opts, errors);
    HB_EXPECT(errors.empty());
    HB_EXPECT(settings.verilog.tasks == hb::verilog::task_style::INLINE);
    HB_EXPECT(!settings.verilog.matching_case);
    HB_EXPECT(settings.verilog.error_on_latch);
    HB_EXPECT(settings.upper_keywords);
}

HB_TEST(test_options_catalog_refuses_a_verilog_choice_it_cannot_act_on)
{
    options opts;
    opts.to = hb::driver::target_language::VHDL;
    opts.conv_options = {{"sys-task", "report"}, {"inout", "split"}, {"vector-type", "slv"}};
    std::vector<std::string> errors;
    resolve_options(opts, errors);
    HB_EXPECT(errors.size() == 3);
}

HB_TEST(options_catalog_takes_the_later_of_two_values_for_one_key)
{
    options opts;
    opts.to = hb::driver::target_language::VERILOG;
    opts.conv_options = {{"multi-arch", "error"}, {"multi-arch", "last"}, {"assert", "drop"},
                         {"assert", "keep"},      {"init-value", "drop"}, {"init-value", "keep"},
                         {"record", "flatten"},   {"record", "packed"},   {"array-port", "flatten"},
                         {"array-port", "error"}};
    std::vector<std::string> errors;
    auto settings = resolve_options(opts, errors);
    HB_EXPECT(!settings.multi_arch_error && !settings.drop_asserts && !settings.drop_init_values);
    HB_EXPECT(!settings.flatten_records && !settings.flatten_array_ports);
}
