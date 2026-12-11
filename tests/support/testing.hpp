// testing.hpp - minimal self-registering test harness.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Reads a VHDL fixture file from tests/snippets/vhdl/<name>. A plain
// free function, not inside hb::testing, so it's called unqualified
// like HB_TEST/HB_EXPECT.
std::string read_vhdl_snippet(std::string_view name);

namespace hb::testing
{

struct test_case {
    std::string name;
    std::function<void()> body;
};

std::vector<test_case> &registry();

struct registrar {
    registrar(std::string name, std::function<void()> body)
    {
        registry().push_back({std::move(name), std::move(body)});
    }
};

inline int run_all()
{
    int failures = 0;
    for (const test_case &test : registry()) {
        try {
            test.body();
            std::cout << "[ PASS ] " << test.name << '\n';
        } catch (const std::exception &e) {
            std::cout << "[ FAIL ] " << test.name << ": " << e.what() << '\n';
            ++failures;
        }
    }
    return failures;
}

} // namespace hb::testing

#define HB_TEST(name)                                                                              \
    static void name();                                                                            \
    static ::hb::testing::registrar registrar_##name(#name, name);                                 \
    static void name()

#define HB_EXPECT(cond)                                                                            \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            throw std::runtime_error("HB_EXPECT failed: " #cond " at " __FILE__ ":" +              \
                                     std::to_string(__LINE__));                                    \
        }                                                                                          \
    } while (0)
