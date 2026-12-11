// test_intern.cpp - behavior: identical spellings share one address.
// SPDX-License-Identifier: Apache-2.0
#include "common/intern.hpp"
#include "testing.hpp"

using hb::common::intern_table;

HB_TEST(intern_deduplicates_identical_spellings)
{
    intern_table table;
    std::string_view a = table.intern("clk");
    std::string_view b = table.intern("clk");
    HB_EXPECT(a.data() == b.data());
}

HB_TEST(intern_keeps_different_spellings_distinct)
{
    intern_table table;
    std::string_view a = table.intern("clk");
    std::string_view b = table.intern("rst");
    HB_EXPECT(a != b);
    HB_EXPECT(a == "clk");
    HB_EXPECT(b == "rst");
}

HB_TEST(intern_survives_a_temporary_source_string)
{
    intern_table table;
    std::string_view interned;
    {
        std::string temp = "wr_en";
        interned = table.intern(temp);
    }
    HB_EXPECT(interned == "wr_en");
}
