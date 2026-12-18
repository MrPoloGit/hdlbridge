// test_portability.cpp - behavior that must not depend on the platform or compiler.
// SPDX-License-Identifier: Apache-2.0
#include "common/checked.hpp"
#include "common/json.hpp"
#include "common/source_manager.hpp"
#include "testing.hpp"

#include <limits>

using hb::common::checked_add;
using hb::common::checked_mul;
using hb::common::checked_sub;

namespace
{

constexpr long long top = std::numeric_limits<long long>::max();
constexpr long long bottom = std::numeric_limits<long long>::min();

} // namespace

HB_TEST(checked_arithmetic_reports_overflow_at_both_ends)
{
    HB_EXPECT(checked_add(top - 1, 1) == top);
    HB_EXPECT(!checked_add(top, 1));
    HB_EXPECT(!checked_add(bottom, -1));
    HB_EXPECT(checked_sub(bottom + 1, 1) == bottom);
    HB_EXPECT(!checked_sub(bottom, 1));
    HB_EXPECT(!checked_sub(0, bottom));
    HB_EXPECT(checked_mul(top / 2, 2) == top - 1);
    HB_EXPECT(!checked_mul(top / 2 + 1, 2));
    HB_EXPECT(!checked_mul(bottom, -1));
    HB_EXPECT(!checked_mul(-1, bottom));
    HB_EXPECT(checked_mul(bottom / 2, 2) == bottom);
    HB_EXPECT(!checked_mul(2, bottom / 2 - 1));
    HB_EXPECT(checked_mul(0, bottom) == 0);
}

HB_TEST(byte_order_mark_is_dropped_only_at_the_start)
{
    HB_EXPECT(hb::common::without_bom("\xEF\xBB\xBF"
                                      "module m;") == "module m;");
    HB_EXPECT(hb::common::without_bom("module m;") == "module m;");
    HB_EXPECT(hb::common::without_bom("a\xEF\xBB\xBF") == "a\xEF\xBB\xBF");
}

HB_TEST(json_text_escapes_what_windows_paths_hold)
{
    HB_EXPECT(hb::common::json_text("out\\top.sv") == "out\\\\top.sv");
    HB_EXPECT(hb::common::json_text("a\"b") == "a\\\"b");
    HB_EXPECT(hb::common::json_text("a\tb") == "a\\u0009b");
}
