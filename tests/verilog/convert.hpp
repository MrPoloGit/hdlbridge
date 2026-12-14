// convert.hpp - the whole Verilog to VHDL pipeline on a string, for tests and fuzzing.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/vhdl_emitter.hpp"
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
                           [](const auto &d) { return d.level == hb::common::severity::error; });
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
    for (const hb::verilog::module_decl *m : parsed) {
        auto found = lowered.find(m->name);
        bool has_children =
            found != lowered.end() &&
            std::all_of(found->second->instances.begin(), found->second->instances.end(),
                        [&](const auto &i) { return lowered.contains(i.module_name); });
        if (has_children) {
            out.vhdl += hb::emit::emit_vhdl(*found->second, "test.v", lowered, nullptr, style);
        }
    }
    out.diagnostics = diagnostics.diagnostics();
    return out;
}

} // namespace hb::testing
