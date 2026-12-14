// loop.hpp - unrolling a 'for', shared by the files that do it.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <format>

#include "verilog/lowerer.hpp"

namespace hb::verilog
{

// Calls `body` once for each value of the counter, which is a constant inside it.
template <typename Body> void lowerer::unroll(const stmt &s, const Body &body)
{
    constexpr int max_iterations = 8192;
    symbol *counter = loop_counter(s);
    if (!counter) {
        return;
    }
    std::string_view name = s.start->target->text;
    require_defaults(s.start->value);
    long long value = evaluate(*s.start->value).value;
    for (int i = 0;; ++i) {
        binding names(symbols_);
        names.bind(name, counter_value(*find(name), value));
        if (!is_constant_expression(*s.value) || !is_constant_expression(*s.step->value)) {
            error(s.loc, "a 'for' needs a constant test and step, apart from its counter");
            return;
        }
        if (i == 0) {
            require_defaults(s.value);
            require_defaults(s.step->value);
        }
        if (evaluate(*s.value).value == 0) {
            return;
        }
        if (i >= max_iterations) {
            error(s.loc, std::format("this loop runs more than {} times", max_iterations));
            return;
        }
        body(*s.then_body);
        value = evaluate(*s.step->value).value;
    }
}

} // namespace hb::verilog
