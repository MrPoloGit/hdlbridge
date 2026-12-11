// test_arena.cpp - behavior: distinct, aligned allocations from one arena.
// SPDX-License-Identifier: Apache-2.0
#include "common/arena.hpp"
#include "testing.hpp"

#include <cstdint>

using hb::common::arena;

HB_TEST(arena_allocates_distinct_objects)
{
    arena a;
    int *x = a.make<int>(1);
    int *y = a.make<int>(2);
    HB_EXPECT(x != y);
    HB_EXPECT(*x == 1);
    HB_EXPECT(*y == 2);
}

HB_TEST(arena_respects_alignment_across_odd_sized_allocations)
{
    arena a;
    a.allocate_bytes(1, 1);
    auto *aligned = a.make<std::uint64_t>(std::uint64_t{42});
    HB_EXPECT(reinterpret_cast<std::uintptr_t>(aligned) % alignof(std::uint64_t) == 0);
    HB_EXPECT(*aligned == 42);
}

HB_TEST(arena_spans_multiple_blocks)
{
    arena a;
    for (int i = 0; i < 100000; ++i) {
        int *value = a.make<int>(i);
        HB_EXPECT(*value == i);
    }
}
