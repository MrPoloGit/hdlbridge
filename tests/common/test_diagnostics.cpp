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
