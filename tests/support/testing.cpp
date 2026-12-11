// testing.cpp - minimal self-registering test harness.
// SPDX-License-Identifier: Apache-2.0
#include "testing.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

#ifndef HB_VHDL_SNIPPETS_DIR
#error "HB_VHDL_SNIPPETS_DIR must be defined by the build (see tests/CMakeLists.txt)"
#endif

std::string read_vhdl_snippet(std::string_view name)
{
    std::string path = std::string(HB_VHDL_SNIPPETS_DIR) + "/" + std::string(name);
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("read_vhdl_snippet: cannot open '" + path + "'");
    }
    std::ostringstream contents;
    contents << in.rdbuf();
    return contents.str();
}

namespace hb::testing
{

std::vector<test_case> &registry()
{
    static std::vector<test_case> instance;
    return instance;
}

} // namespace hb::testing
