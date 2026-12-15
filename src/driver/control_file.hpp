// control_file.hpp - .hbc control file parsing.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

namespace hb::driver
{

// One directive from a .hbc control file (plan.md section 5). Scope
// (-unit/-file/-lines) is recorded but not yet applied by any milestone.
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
};

struct control_file_result {
    std::vector<control_directive> directives;
    std::vector<std::string> errors;

    bool ok() const { return errors.empty(); }
};

[[nodiscard]] control_file_result parse_control_file(const std::string &path);

} // namespace hb::driver
