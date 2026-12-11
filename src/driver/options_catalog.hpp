// options_catalog.hpp - validates and resolves --opt/--style/--style-preset
// against docs/PLAN.md section 5's own tables.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "driver/args.hpp"

namespace hb::driver
{

// The handful of settings this project's pipeline actually consults
// today, resolved from `options::conv_options`/`style_options`/
// `style_preset` against the full catalog docs/PLAN.md section 5 lists.
// Every other key/value pair in that catalog is still validated (an
// unknown key or value is always an error, matching "unknown arguments
// are errors" from section 5's own text), but has no field here: it
// either already matches this project's one implemented behavior
// silently, or errors as not implemented yet -- see options_catalog.cpp
// for the full key-by-key accounting.
struct resolved_settings {
    bool multi_arch_error = false; // '--opt multi-arch=error'
    bool drop_asserts = false;     // '--opt assert=drop'
    bool drop_init_values = false; // '--opt init-value=drop'

    int indent_width = 4;   // '--style indent=N' (1 to 8)
    char indent_char = ' '; // '--style indent-char=space|tab'
    bool crlf = false;      // '--style line-ending=crlf'
};

// Validates every entry of `opts.conv_options`, `opts.style_options` and
// `opts.style_preset` against the catalog, appending one error per
// unknown key, unknown value, or recognized-but-not-yet-implemented
// value to `errors` (never throws, never stops at the first one).
// Returns the settings resolved from whatever *did* validate, regardless
// of whether any error was appended -- a caller that finds `errors`
// non-empty is expected to report them and exit without converting
// anything, same as any other usage error.
resolved_settings resolve_options(const options &opts, std::vector<std::string> &errors);

} // namespace hb::driver
