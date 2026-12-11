// sv_emitter.hpp - renders an IR module as SystemVerilog text.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "ir/ir.hpp"

namespace hb::emit
{

// One recorded identifier change, for `--name-map` (docs/PLAN.md section
// 4 and 5). The only cause so far: a name that collides with a
// SystemVerilog keyword is escaped (the `keyword-name` option's default,
// `escape`); later milestones' renaming causes (library collisions,
// mangled overloads, ...) add to this, not replace it.
struct name_mapping {
    std::string original;
    std::string renamed;
};

// The handful of '--style' keys this emitter actually varies output
// for (docs/PLAN.md section 5; driver/options_catalog.hpp resolves the
// rest of the catalog, which is either already this emitter's one
// fixed behavior or not implemented yet). Defaults match what this
// emitter always did before this struct existed.
struct style_options {
    int indent_width = 4;   // 'indent=N', 1 to 8
    char indent_char = ' '; // 'indent-char=space|tab'
    bool crlf = false;      // 'line-ending=crlf' ('lf' is the default)
};

// Renders `module` as a single SystemVerilog module. `source_file` is
// recorded in a header comment (docs/STYLE.md: "Generated HDL: header
// with source and version, no timestamp"). Never writes to disk itself;
// the driver is responsible for atomic output. If `name_map` is given,
// every renamed identifier is appended to it, original name first, each
// name at most once.
std::string emit_systemverilog(const hb::ir::module &module, std::string_view source_file,
                               std::vector<name_mapping> *name_map = nullptr,
                               const style_options &style = {});

} // namespace hb::emit
