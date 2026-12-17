// sv_emitter.hpp - renders an IR module as SystemVerilog text.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "common/comments.hpp"
#include "ir/ir.hpp"

namespace hb::emit
{

// One recorded identifier change, for `--name-map` (docs/PLAN.md sections 4 and 5). The only cause
// so far: a name colliding with a SystemVerilog keyword is escaped (`keyword-name` default
// `escape`). Later renaming causes add to this.
struct name_mapping {
    std::string original;
    std::string renamed;
};

// The '--style' keys this emitter varies output for (docs/PLAN.md section 5).
// driver/options_catalog.hpp handles the rest: either this emitter's one fixed behavior, or not
// implemented yet. Defaults match the pre-struct behavior.
struct style_options {
    int indent_width = 4;        // 'indent=N', 1 to 8
    char indent_char = ' ';      // 'indent-char=space|tab'
    bool crlf = false;           // 'line-ending=crlf' ('lf' is the default)
    bool upper_keywords = false; // 'keyword-case=upper', VHDL output only
    bool vhdl93 = false;         // '--std 93', VHDL output only
};

// Renders `module` as one SystemVerilog module. `source_file` goes in a header comment
// (docs/STYLE.md: no timestamp). Never writes to disk; the driver does atomic output. If `name_map`
// is given, each renamed identifier is appended once, original name first.
std::string emit_systemverilog(const hb::ir::module &module, std::string_view source_file,
                               std::vector<name_mapping> *name_map = nullptr,
                               const style_options &style = {},
                               const hb::common::comment_table *comments = nullptr);

// What `emit_verilog` returns: `errors` is non-empty when the IR holds something Verilog-2005
// cannot say, and `text` must not be written then.
struct verilog_result {
    std::string text;
    std::vector<std::string> errors;
};

// Renders `module` as Verilog-2005, after `hb::ir::lower_for_verilog` removed what that language
// lacks (packages, enums, records, size casts, `return`, `break`). Otherwise as above.
verilog_result emit_verilog(const hb::ir::module &module, std::string_view source_file,
                            std::vector<name_mapping> *name_map = nullptr,
                            const style_options &style = {},
                            const hb::common::comment_table *comments = nullptr);

// SystemVerilog for a module `hb::ir::lower_for_verilog` rewrote: Verilog input, so the output
// only spells it anew ('logic', 'always_ff', 'always_comb'). `errors` as for `emit_verilog`.
verilog_result emit_upgraded(const hb::ir::module &module, std::string_view source_file,
                             std::vector<name_mapping> *name_map = nullptr,
                             const style_options &style = {},
                             const hb::common::comment_table *comments = nullptr);

// Renders a type package, which must be compiled ahead of the modules importing it.
std::string emit_type_package(const hb::ir::type_package &package, std::string_view source_file,
                              std::vector<name_mapping> *name_map = nullptr,
                              const style_options &style = {});

} // namespace hb::emit
