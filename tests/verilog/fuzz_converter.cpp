// fuzz_converter.cpp - libFuzzer harness for Verilog to VHDL or SV: no crash or hang passes.
// `make fuzz` (Clang only) starts from the equivalence cases' Verilog.
// SPDX-License-Identifier: Apache-2.0
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "convert.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    std::string_view text(reinterpret_cast<const char *>(data), size); // NOLINT(*-reinterpret-cast)
    if (text.find("`include") != std::string_view::npos) {
        return 0; // would read whatever file the fuzzer names
    }
    hb::testing::convert(text);
    hb::emit::style_options old_style;
    old_style.vhdl93 = true;
    old_style.upper_keywords = true;
    hb::verilog::lower_options inlined;
    inlined.tasks = hb::verilog::task_style::INLINE;
    inlined.matching_case = false;
    hb::testing::convert(text, inlined, old_style);
    hb::testing::upgrade(text);
    return 0;
}
