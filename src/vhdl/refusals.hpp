// refusals.hpp - the '--opt <name>=error' choices for VHDL input.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>

namespace hb::vhdl
{

// Each refuses what the default value of its option would convert.
struct refusals {
    bool records = false;          // 'record'
    bool nine_value = false;       // 'nine-value'
    bool read_after_write = false; // 'read-after-write'
    bool state_variables = false;  // 'state-variable'
    bool initial_values = false;   // 'init-value'
    bool wait_process = false;     // 'wait-process'
    bool shared_variables = false; // 'shared-var'

    // The option of the first one set, to say which can't apply; empty if none is.
    std::string_view first() const
    {
        if (records) {
            return "record";
        }
        if (nine_value) {
            return "nine-value";
        }
        if (read_after_write) {
            return "read-after-write";
        }
        if (state_variables) {
            return "state-variable";
        }
        if (initial_values) {
            return "init-value";
        }
        if (wait_process) {
            return "wait-process";
        }
        return shared_variables ? "shared-var" : "";
    }
};

} // namespace hb::vhdl
