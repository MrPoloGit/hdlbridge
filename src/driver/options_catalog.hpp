// options_catalog.hpp - validates and resolves --opt/--style/--style-preset
// against docs/PLAN.md section 5's own tables.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "driver/args.hpp"
#include "verilog/lower.hpp"
#include "vhdl/refusals.hpp"

namespace hb::driver
{

// The settings the pipeline consults, resolved from `options::conv_options`/`style_options`/
// `style_preset` against the docs/PLAN.md section 5 catalog. Other keys are still validated,
// but have no field here: they match this pipeline's one behavior or are not implemented.
struct resolved_settings {
    bool multi_arch_error = false;    // '--opt multi-arch=error'
    bool drop_asserts = false;        // '--opt assert=drop'
    bool drop_init_values = false;    // '--opt init-value=drop'
    bool split_clocked = false;       // '--opt clocked-process=split'
    bool strip_comments = false;      // '--style comments=strip'
    bool flatten_array_ports = false; // '--opt array-port=flatten' (Verilog output)
    bool split_array_ports = false;   // '--opt array-port=split' (Verilog output)
    bool flatten_records = false;     // '--opt record=flatten' (Verilog output)

    hb::verilog::lower_options verilog; // '--opt' choices for Verilog input
    hb::vhdl::refusals refuse;          // '--opt <name>=error' for VHDL input

    int indent_width = 4;        // '--style indent=N' (1 to 8)
    char indent_char = ' ';      // '--style indent-char=space|tab'
    bool crlf = false;           // '--style line-ending=crlf'
    bool upper_keywords = false; // '--style keyword-case=upper'
    // VHDL output only:
    bool header = true;            // '--style header=off'
    bool end_labels = false;       // '--style end-labels=add'
    bool compact_ports = false;    // '--style ports=compact'
    bool align = false;            // '--style align=on'
    bool keep_blank_lines = false; // '--style blank-lines=keep'
    int line_width = 0;            // '--style line-width=N', 0 is off
    bool per_source = false;       // '--style layout=per-source'
};

// Validates every entry of `opts.conv_options`, `opts.style_options` and `opts.style_preset`
// against the catalog, one error per unknown key, unknown value, or not-yet-implemented value.
// Returns the settings from what validated; callers must report `errors` and not convert if any.
resolved_settings resolve_options(const options &opts, std::vector<std::string> &errors);

} // namespace hb::driver
