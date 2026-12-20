// lower.hpp - Verilog syntax tree to IR, with every width and signedness made explicit.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <string_view>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "ir/ir.hpp"
#include "verilog/ast.hpp"

namespace hb::verilog
{

// Every module of the design by name, so that instances can be checked against it.
using module_map = std::map<std::string_view, const module_decl *>;

enum class task_style {
    PROCEDURE,
    INLINE,
    ERROR,
};

enum class initial_style {
    VALUES,
    DROP,
    ERROR,
};

// The `--opt` choices that change what a module lowers to (docs/PLAN.md section 5).
struct lower_options {
    task_style tasks = task_style::PROCEDURE;
    initial_style initial = initial_style::VALUES;
    bool matching_case = true; // wildcard-case=matching: 'case?' where VHDL allows it
    bool declare_implicit = true;
    bool error_on_latch = false;
    bool error_on_system_task = false;
    bool error_on_inout = false;
    bool error_on_memory = false;
    bool error_on_unsized = false; // a number without a size used as a value
    bool is_vhdl93 = false;
    bool keeps_verilog = false; // Verilog or SV out: no warnings about VHDL
};

// '-G': `value` replaces the default of `module`'s parameter `name`. False if it has none.
bool override_parameter(const module_decl &module, std::string_view name, expr *value);

// Lowers one module. nullptr, with diagnostics, if anything in it can't be converted exactly.
hb::ir::module *lower(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                      const module_map &modules, const module_decl &module,
                      const lower_options &options = {});

} // namespace hb::verilog
