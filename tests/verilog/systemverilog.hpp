// systemverilog.hpp - the whole SystemVerilog to Verilog pipeline on a string, for tests and
// fuzzing. SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "ir/to_verilog.hpp"
#include "verilog/desugar.hpp"
#include "verilog/lower.hpp"
#include "verilog/parser.hpp"
#include "verilog/preprocessor.hpp"

namespace hb::testing
{

struct sv_result {
    std::string text; // every converted module, in source order
    std::vector<std::string> messages;

    bool writes(std::string_view wanted) const { return text.find(wanted) != std::string::npos; }
    bool says(std::string_view wanted) const
    {
        return std::ranges::any_of(
            messages, [&](const std::string &m) { return m.find(wanted) != std::string::npos; });
    }
};

// The whole SystemVerilog to Verilog pipeline on a string.
inline sv_result to_verilog(std::string_view source, bool flatten_ports = false)
{
    hb::common::arena arena;
    hb::common::diagnostic_engine diagnostics;
    hb::verilog::preprocessor preprocessor(arena, diagnostics, {});
    std::vector<hb::verilog::token> tokens;
    preprocessor.add_text("test.sv", source, nullptr, tokens);
    tokens.emplace_back();
    hb::verilog::parser parser(tokens, arena, diagnostics);
    auto parsed = parser.parse_source();
    sv_result out;
    std::vector<hb::verilog::module_decl *> plain;
    if (!diagnostics.has_errors()) {
        plain = hb::verilog::desugar(parsed, parser.packages(), arena, diagnostics, flatten_ports);
    }
    hb::verilog::module_map modules;
    for (const hb::verilog::module_decl *m : plain) {
        modules.emplace(m->name, m);
    }
    hb::verilog::lower_options options;
    options.to_verilog = true;
    options.matching_case = false;
    for (const hb::verilog::module_decl *m : plain) {
        hb::ir::module *ir = hb::verilog::lower(arena, diagnostics, modules, *m, options);
        if (!ir) {
            continue;
        }
        std::vector<hb::ir::lowering_warning> notes;
        std::vector<std::string> problems = hb::ir::lower_for_verilog(*ir, {}, arena, notes);
        hb::emit::verilog_result emitted = hb::emit::emit_verilog(*ir, "test.sv");
        out.messages.insert(out.messages.end(), problems.begin(), problems.end());
        out.messages.insert(out.messages.end(), emitted.errors.begin(), emitted.errors.end());
        out.text += emitted.text;
    }
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        out.messages.push_back(d.message);
    }
    return out;
}

} // namespace hb::testing
