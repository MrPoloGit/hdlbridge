// control_file.hpp - .hbc control file parsing.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "common/diagnostics.hpp"
#include "driver/args.hpp"

namespace hb::driver
{

// One directive from a .hbc control file (plan.md section 5).
struct control_directive {
    enum class kind {
        SET_OPT,
        SET_STYLE,
        WARN_OFF,
    };

    kind type = kind::SET_OPT;
    std::string name;  // option/style key, or diagnostic code
    std::string value; // option/style value; empty for warn_off

    std::string unit;       // -unit scope, if any
    std::string file_glob;  // -file scope, if any
    std::string line_range; // -lines scope, if any (warn_off only)
    int line = 0;           // in the control file
};

struct control_file_result {
    std::vector<control_directive> directives;
    std::vector<std::string> errors;

    bool ok() const { return errors.empty(); }
};

[[nodiscard]] control_file_result parse_control_file(const std::string &path);

// Reads `opts.control_files`. Their 'set's go after the command line's options, so they win; their
// 'warn_off's are returned. `errors` gets what is wrong or not supported; then don't convert.
[[nodiscard]] std::vector<hb::common::suppression>
apply_control_files(options &opts, std::vector<std::string> &errors);

} // namespace hb::driver
