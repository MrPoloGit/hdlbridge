// fuzz_systemverilog.cpp - libFuzzer harness for SystemVerilog to Verilog and VHDL: no crash, no
// hang. `make fuzz` (Clang only) starts from the SystemVerilog equivalence cases.
// SPDX-License-Identifier: Apache-2.0
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "systemverilog.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    std::string_view text(reinterpret_cast<const char *>(data), size); // NOLINT(*-reinterpret-cast)
    if (text.find("`include") != std::string_view::npos) {
        return 0; // would read whatever file the fuzzer names
    }
    hb::testing::to_verilog(text, true);
    hb::testing::to_vhdl(text);
    hb::testing::to_vhdl(text, true);
    return 0;
}
