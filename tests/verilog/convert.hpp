// convert.hpp - the whole pipeline from a Verilog string, for tests and fuzzing.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "emit/vhdl_emitter.hpp"
#include "ir/to_verilog.hpp"
#include "ir/upgrade.hpp"
#include "verilog/lower.hpp"
#include "verilog/parser.hpp"
#include "verilog/preprocessor.hpp"

namespace hb::testing
{

struct conversion {
    std::string vhdl; // every converted module, in source order
    std::vector<hb::common::diagnostic> diagnostics;

    bool has_error() const
    {
        return std::any_of(diagnostics.begin(), diagnostics.end(),
                           [](const auto &d) { return d.level == hb::common::severity::ERROR; });
    }
    // Whether a diagnostic mentions `text`, or has it as its warning code.
    bool says(std::string_view text) const
    {
        return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto &d) {
            return d.code == text || d.message.find(text) != std::string::npos;
        });
    }
    bool writes(std::string_view text) const { return vhdl.find(text) != std::string::npos; }
};

inline conversion convert(std::string_view source, const hb::verilog::lower_options &options = {},
                          const hb::emit::style_options &style = {})
{
    hb::common::arena arena;
    hb::common::diagnostic_engine diagnostics;
    hb::verilog::preprocessor preprocessor(arena, diagnostics, {});
    std::vector<hb::verilog::token> tokens;
    preprocessor.add_text("test.v", source, nullptr, tokens);
    tokens.emplace_back();
    auto parsed = hb::verilog::parser(tokens, arena, diagnostics).parse_source();
    hb::verilog::module_map modules;
    for (const hb::verilog::module_decl *m : parsed) {
        modules.emplace(m->name, m);
    }
    hb::emit::ir_modules lowered;
    if (!diagnostics.has_errors()) {
        for (const hb::verilog::module_decl *m : parsed) {
            if (hb::ir::module *ir = hb::verilog::lower(arena, diagnostics, modules, *m, options)) {
                lowered.emplace(ir->name, ir);
            }
        }
    }
    conversion out;
    hb::emit::drop_incomplete(lowered);
    for (const hb::verilog::module_decl *m : parsed) {
        auto found = lowered.find(m->name);
        if (found != lowered.end()) {
            out.vhdl += hb::emit::emit_vhdl(*found->second, "test.v", lowered, nullptr, style);
        }
    }
    out.diagnostics = diagnostics.diagnostics();
    return out;
}

// The same, to SystemVerilog: empty if a module has an error.
inline std::string upgrade(std::string_view source)
{
    hb::common::arena arena;
    hb::common::diagnostic_engine diagnostics;
    hb::verilog::preprocessor preprocessor(arena, diagnostics, {});
    std::vector<hb::verilog::token> tokens;
    preprocessor.add_text("test.v", source, nullptr, tokens);
    tokens.emplace_back();
    auto parsed = hb::verilog::parser(tokens, arena, diagnostics).parse_source();
    hb::verilog::module_map modules;
    for (const hb::verilog::module_decl *m : parsed) {
        modules.emplace(m->name, m);
    }
    hb::verilog::lower_options options;
    options.keeps_verilog = true;
    options.matching_case = false;
    std::string out;
    for (const hb::verilog::module_decl *m : parsed) {
        if (diagnostics.has_errors()) {
            return {};
        }
        if (hb::ir::module *ir = hb::verilog::lower(arena, diagnostics, modules, *m, options)) {
            std::vector<hb::ir::lowering_warning> notes;
            if (hb::ir::lower_for_verilog(*ir, {}, arena, notes).empty()) {
                hb::ir::upgrade_for_systemverilog(*ir, arena);
                out += hb::emit::emit_upgraded(*ir, "test.v").text;
            }
        }
    }
    return diagnostics.has_errors() ? std::string{} : out;
}

} // namespace hb::testing
