// process_analysis.hpp - what the statements of a process read and assign.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <set>
#include <span>
#include <string_view>

#include "common/arena.hpp"
#include "ir/ir.hpp"
#include "verilog/amount.hpp"

namespace hb::verilog
{

// How one signal is used, in program order.
struct access_order {
    bool reads_after_write = false;
    bool reads_before_assigned = false; // read while some path hasn't assigned all of it
    bool is_always_assigned = false;    // all of it, on every path
};

access_order accesses(std::span<hb::ir::stmt *const> body, std::string_view name);

// Whether an 'if' or 'case' always runs one of its bodies.
bool is_exhaustive(const hb::ir::stmt &s);

bool is_assigned_in(std::span<hb::ir::stmt *const> body, std::string_view name);

std::set<std::string_view> read_signals(std::span<hb::ir::stmt *const> body);

// Signals that some path assigns and another leaves alone.
std::set<std::string_view> latched_signals(std::span<hb::ir::stmt *const> body);

// Makes every read and write of `name` in `body` use `variable`.
void rename_to_variable(hb::common::arena &arena, std::span<hb::ir::stmt *> body,
                        std::string_view name, std::string_view variable);

// `body` with 'name <= variable' where the process ends, and 'variable := name' first if asked.
std::span<hb::ir::stmt *> with_copies(hb::common::arena &arena, const hb::ir::process &p,
                                      std::string_view name, const amount &width,
                                      std::string_view variable, bool needs_start);

} // namespace hb::verilog
