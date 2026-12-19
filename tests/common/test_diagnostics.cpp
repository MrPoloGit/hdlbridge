// test_diagnostics.cpp - behavior: -Wno-/-Werror-/--strict policy.
// SPDX-License-Identifier: Apache-2.0
#include "common/diagnostics.hpp"
#include "testing.hpp"

using hb::common::diagnostic_engine;
using hb::common::severity;

HB_TEST(diagnostics_error_always_counts)
{
    diagnostic_engine engine;
    engine.report(severity::ERROR, {}, "boom");
    HB_EXPECT(engine.has_errors());
    HB_EXPECT(engine.diagnostics().size() == 1);
}

HB_TEST(diagnostics_disabled_warning_is_dropped)
{
    diagnostic_engine engine;
    engine.disable("WIDTH");
    engine.report(severity::WARNING, {}, "narrowing", "WIDTH");
    HB_EXPECT(engine.diagnostics().empty());
    HB_EXPECT(!engine.has_errors());
}

HB_TEST(diagnostics_promoted_warning_becomes_error)
{
    diagnostic_engine engine;
    engine.promote_to_error("WIDTH");
    engine.report(severity::WARNING, {}, "narrowing", "WIDTH");
    HB_EXPECT(engine.has_errors());
    HB_EXPECT(engine.diagnostics().front().level == severity::ERROR);
}

HB_TEST(diagnostics_strict_promotes_every_warning)
{
    diagnostic_engine engine;
    engine.set_strict(true);
    engine.report(severity::WARNING, {}, "whatever", "SOME_CODE");
    HB_EXPECT(engine.has_errors());
}

HB_TEST(diagnostics_no_fatal_overrides_strict_and_promotion)
{
    diagnostic_engine engine;
    engine.set_strict(true);
    engine.promote_to_error("WIDTH");
    engine.set_no_fatal_warnings(true);
    engine.report(severity::WARNING, {}, "narrowing", "WIDTH");
    HB_EXPECT(!engine.has_errors());
    HB_EXPECT(engine.diagnostics().front().level == severity::WARNING);
}

HB_TEST(diagnostics_format_includes_location_and_code)
{
    diagnostic_engine engine;
    engine.report(severity::WARNING, {"top.vhd", 12, 5}, "signal narrows", "WIDTH");
    std::string text = hb::common::format(engine.diagnostics().front());
    HB_EXPECT(text == "top.vhd:12:5: warning: signal narrows [WIDTH]");
}

HB_TEST(diagnostics_suppression_is_limited_to_its_code_file_and_lines)
{
    diagnostic_engine engine;
    engine.suppress({"WIDTH", "rtl/old?.v", 40, 62});
    engine.report(severity::WARNING, {"/home/x/rtl/old1.v", 40, 1}, "in", "WIDTH");
    engine.report(severity::WARNING, {"rtl\\old2.v", 62, 1}, "in, Windows spelling", "WIDTH");
    HB_EXPECT(engine.diagnostics().empty());
    engine.report(severity::WARNING, {"rtl/old1.v", 63, 1}, "line past", "WIDTH");
    engine.report(severity::WARNING, {"rtl/new.v", 50, 1}, "other file", "WIDTH");
    engine.report(severity::WARNING, {"myrtl/old1.v", 50, 1}, "other directory", "WIDTH");
    engine.report(severity::WARNING, {"rtl/old1.v", 50, 1}, "other code", "LATCH");
    HB_EXPECT(engine.diagnostics().size() == 4);
    engine.report(severity::ERROR, {"rtl/old1.v", 50, 1}, "errors stay", "WIDTH");
    HB_EXPECT(engine.has_errors());
}

HB_TEST(diagnostics_suppression_without_a_scope_covers_everything_and_beats_strict)
{
    diagnostic_engine engine;
    engine.set_strict(true);
    engine.suppress({"LATCH", "*", 0, 0});
    engine.suppress({"WIDTH", "", 0, 0});
    engine.report(severity::WARNING, {"a.v", 0, 0}, "one", "LATCH");
    engine.report(severity::WARNING, {}, "two", "WIDTH");
    HB_EXPECT(engine.diagnostics().empty());
    HB_EXPECT(!engine.has_errors());
}

HB_TEST(diagnostics_lists_a_repeat_once_but_still_counts_it)
{
    diagnostic_engine engine;
    engine.report(severity::ERROR, {"a.v", 1, 2}, "boom");
    engine.report(severity::ERROR, {"a.v", 1, 2}, "boom");
    engine.report(severity::ERROR, {"a.v", 1, 3}, "boom");
    HB_EXPECT(engine.diagnostics().size() == 2);
    HB_EXPECT(engine.error_count() == 3);
}
