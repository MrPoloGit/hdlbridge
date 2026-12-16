// lower_drivers.cpp - no bit may be driven from two places.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <format>
#include <limits>

namespace hb::verilog
{

namespace
{

struct bits {
    long long low = 0;
    long long high = std::numeric_limits<long long>::max();
};

// The bits (or words) of its signal that a target drives; all of it when that isn't fixed.
bits driven_by(const hb::ir::expr *target)
{
    bits out;
    for (const hb::ir::expr *at = target; at && at->kind != hb::ir::expr_kind::NAME; at = at->a) {
        if (at->a && at->a->kind != hb::ir::expr_kind::NAME) {
            continue; // bits of a memory word: the word is what is driven
        }
        if (at->kind == hb::ir::expr_kind::SLICE && !at->slice_hi_expr) {
            out = {at->slice_lo, at->slice_hi};
        } else if (at->kind == hb::ir::expr_kind::INDEX &&
                   at->b->kind == hb::ir::expr_kind::INT_CONST) {
            out.low = out.high = std::stoll(std::string(at->b->text));
        }
    }
    return out;
}

using driver_map = std::map<std::string_view, std::vector<std::pair<int, bits>>>;

// Inside a generate only whole signals are certain: a bit picked by its counter can't be told
// apart from here.
void collect(std::span<hb::ir::stmt *const> body, int driver, bool is_generated, driver_map &out)
{
    for (const hb::ir::stmt *s : body) {
        bool is_drive = s->kind == hb::ir::stmt_kind::ASSIGN && !s->is_variable;
        if (is_drive && (!is_generated || !s->target_expr)) {
            out[s->target].emplace_back(driver, driven_by(s->target_expr));
        }
        for (const hb::ir::if_branch &branch : s->branches) {
            collect(branch.body, driver, is_generated, out);
        }
        for (const hb::ir::case_choice &choice : s->cases) {
            collect(choice.body, driver, is_generated, out);
        }
        collect(s->body, driver, is_generated, out);
    }
}

bool overlaps(const std::vector<std::pair<int, bits>> &drivers)
{
    for (std::size_t i = 0; i < drivers.size(); ++i) {
        for (std::size_t j = i + 1; j < drivers.size(); ++j) {
            const auto &[first, a] = drivers[i];
            const auto &[second, b] = drivers[j];
            if (first != second && a.low <= b.high && b.low <= a.high) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

// Every continuous assignment, process, instance output and generate is one driver. Returns
// the signals the region drives.
std::set<std::string_view> lowerer::check_drivers(const region_parts &parts, bool is_generated)
{
    driver_map drivers;
    int driver = 0;
    for (const hb::ir::concurrent_assign &a : parts.assigns) {
        if (!is_generated || !a.target_expr) {
            drivers[a.target].emplace_back(driver++, driven_by(a.target_expr));
        }
    }
    for (const hb::ir::process &p : parts.processes) {
        collect(p.body, driver++, is_generated, drivers);
    }
    for (const auto *names : {&parts.instance_outputs, &parts.generate_outputs}) {
        for (std::string_view name : *names) {
            drivers[name].emplace_back(driver++, bits{});
        }
    }
    std::set<std::string_view> driven;
    for (const auto &[name, list] : drivers) {
        driven.insert(name);
        if (overlaps(list)) {
            const symbol *s = find(name);
            error(s ? s->loc : module_.loc,
                  std::format("'{}' is driven from more than one place", name));
        }
    }
    // A generate block's own signals are no business of the one around it.
    if (is_generated) {
        for (const hb::ir::signal &local : parts.signals) {
            driven.erase(local.name);
        }
    }
    return driven;
}

} // namespace hb::verilog
