// process_analysis.cpp - reads, writes and latches in a process body.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/process_analysis.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace hb::verilog
{

namespace
{

using hb::ir::expr;
using hb::ir::expr_kind;
using hb::ir::stmt;
using hb::ir::stmt_kind;

template <typename Expr, typename Visit> void for_each_name(Expr *e, const Visit &visit)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::name) {
        visit(*e);
        return;
    }
    for (expr *child : {e->a, e->b, e->c, e->slice_hi_expr, e->slice_lo_expr}) {
        for_each_name(child, visit);
    }
    for (expr *child : e->args) {
        for_each_name(child, visit);
    }
}

// The index and bound expressions of a target, which are read; its base name is not.
template <typename Visit> void for_each_read_of_target(const expr *target, const Visit &visit)
{
    for (const expr *at = target; at && at->kind != expr_kind::name; at = at->a) {
        for (expr *child : {at->b, at->slice_hi_expr, at->slice_lo_expr}) {
            for_each_name(child, visit);
        }
    }
}

// Every expression a statement reads itself, not counting its sub-statements.
template <typename Visit> void for_each_read(const stmt &s, const Visit &visit)
{
    for_each_name(s.value, visit);
    for_each_name(s.selector, visit);
    for_each_read_of_target(s.target_expr, visit);
    for (const expr *arg : s.call_args) {
        for_each_name(arg, visit);
    }
    for (const hb::ir::if_branch &branch : s.branches) {
        for_each_name(branch.condition, visit);
    }
}

template <typename Visit> void for_each_body(const stmt &s, const Visit &visit)
{
    for (const hb::ir::if_branch &branch : s.branches) {
        visit(branch.body);
    }
    for (const hb::ir::case_choice &choice : s.cases) {
        visit(choice.body);
    }
    if (s.kind == stmt_kind::for_loop || s.kind == stmt_kind::while_loop ||
        s.kind == stmt_kind::procedure_call) {
        visit(s.body);
    }
}

} // namespace

// Whether an 'if' or 'case' always runs one of its bodies.
bool is_exhaustive(const stmt &s)
{
    if (s.kind == stmt_kind::for_loop || s.kind == stmt_kind::procedure_call) {
        return true; // a loop is taken to run at least once
    }
    if (s.kind == stmt_kind::if_stmt) {
        return !s.branches.empty() && !s.branches.back().condition;
    }
    std::size_t values = 0;
    for (const hb::ir::case_choice &choice : s.cases) {
        if (choice.is_others) {
            return true;
        }
        for (const expr *value : choice.values) {
            std::string_view bits = value->text;
            auto ignored = s.is_matching ? std::count(bits.begin(), bits.end(), '-') : 0;
            values += std::size_t{1} << std::min<long long>(ignored, 30);
        }
    }
    int width = s.selector ? s.selector->width : 0;
    return width > 0 && width < 20 && values == (std::size_t{1} << width);
}

namespace
{

struct walk_state {
    bool is_written = false;  // on some path
    bool is_assigned = false; // wholly, on every path
};

void walk(std::span<stmt *const> body, std::string_view name, walk_state &state,
          access_order &order)
{
    for (const stmt *s : body) {
        for_each_read(*s, [&](const expr &read) {
            if (read.text == name) {
                order.reads_after_write = order.reads_after_write || state.is_written;
                order.reads_before_assigned = order.reads_before_assigned || !state.is_assigned;
            }
        });
        if (s->kind == stmt_kind::assign) {
            if (s->target == name) {
                state.is_written = true;
                state.is_assigned = state.is_assigned || !s->target_expr;
            }
            continue;
        }
        walk_state joined{state.is_written, true};
        for_each_body(*s, [&](std::span<stmt *const> inner) {
            walk_state branch = state;
            walk(inner, name, branch, order);
            if (s->kind == stmt_kind::for_loop || s->kind == stmt_kind::while_loop) {
                walk(inner, name, branch, order); // what one turn writes, the next may read
            }
            if (s->kind == stmt_kind::while_loop) { // and so may the next test
                for_each_read(*s, [&](const expr &read) {
                    order.reads_after_write =
                        order.reads_after_write || (read.text == name && branch.is_written);
                });
            }
            joined.is_written = joined.is_written || branch.is_written;
            joined.is_assigned = joined.is_assigned && branch.is_assigned;
        });
        state.is_written = joined.is_written;
        state.is_assigned = state.is_assigned || (is_exhaustive(*s) && joined.is_assigned);
    }
}

// A target as a key: the name, and which bits or word of it when they are fixed.
std::string target_key(const stmt &s)
{
    std::string key(s.target);
    for (const expr *at = s.target_expr; at && at->kind != expr_kind::name; at = at->a) {
        if (at->kind == expr_kind::slice && !at->slice_hi_expr) {
            key += std::format("[{}:{}]", at->slice_hi, at->slice_lo);
        } else if (at->kind == expr_kind::index && at->b->kind == expr_kind::int_const) {
            key += std::format("[{}]", at->b->text);
        } else {
            key += "[?]";
        }
    }
    return key;
}

struct assigned_keys {
    std::set<std::string> always;
    std::set<std::pair<std::string, std::string_view>> sometimes; // key and name
};

std::set<std::string> assignments(std::span<stmt *const> body, assigned_keys &all)
{
    std::set<std::string> always;
    for (const stmt *s : body) {
        if (s->kind == stmt_kind::assign) {
            std::string key = target_key(*s);
            all.sometimes.emplace(key, s->target);
            always.insert(std::move(key));
            continue;
        }
        bool is_first = true;
        std::set<std::string> shared;
        for_each_body(*s, [&](std::span<stmt *const> inner) {
            std::set<std::string> branch = assignments(inner, all);
            if (is_first) {
                shared = std::move(branch);
                is_first = false;
                return;
            }
            std::erase_if(shared, [&](const std::string &k) { return !branch.contains(k); });
        });
        if (is_exhaustive(*s)) {
            always.merge(shared);
        }
    }
    return always;
}

void rename_in(expr *e, std::string_view name, std::string_view variable)
{
    for_each_name(e, [&](expr &found) {
        if (found.text == name) {
            found.text = variable;
        }
    });
}

stmt *copy_statement(hb::common::arena &arena, std::string_view to, std::string_view from,
                     const amount &width, bool is_variable)
{
    auto *value = arena.make<expr>();
    value->text = from;
    value->width = static_cast<int>(width.value);
    auto *s = arena.make<stmt>();
    s->target = to;
    s->value = value;
    s->is_variable = is_variable;
    return s;
}

std::span<stmt *> appended(hb::common::arena &arena, std::span<stmt *> body, stmt *last)
{
    std::vector<stmt *> out(body.begin(), body.end());
    out.push_back(last);
    return hb::common::make_array<stmt *>(arena, out);
}

} // namespace

bool is_assigned_in(std::span<stmt *const> body, std::string_view name)
{
    return std::any_of(body.begin(), body.end(), [&](const stmt *s) {
        if (s->kind == stmt_kind::assign) {
            return s->target == name;
        }
        bool found = false;
        for_each_body(*s, [&](std::span<stmt *const> inner) {
            found = found || is_assigned_in(inner, name);
        });
        return found;
    });
}

access_order accesses(std::span<stmt *const> body, std::string_view name)
{
    access_order order;
    walk_state state;
    walk(body, name, state, order);
    order.is_always_assigned = state.is_assigned;
    return order;
}

std::set<std::string_view> read_signals(std::span<stmt *const> body)
{
    std::set<std::string_view> names;
    for (const stmt *s : body) {
        for_each_read(*s, [&](const expr &read) { names.insert(read.text); });
        for_each_body(*s, [&](std::span<stmt *const> inner) { names.merge(read_signals(inner)); });
    }
    return names;
}

std::set<std::string_view> latched_signals(std::span<stmt *const> body)
{
    assigned_keys all;
    std::set<std::string> always = assignments(body, all);
    std::set<std::string_view> latched;
    for (const auto &[key, name] : all.sometimes) {
        if (!always.contains(key) && !always.contains(std::string(name))) {
            latched.insert(name);
        }
    }
    return latched;
}

void rename_to_variable(hb::common::arena &arena, std::span<stmt *> body, std::string_view name,
                        std::string_view variable)
{
    for (stmt *s : body) {
        rename_in(s->value, name, variable);
        rename_in(s->selector, name, variable);
        rename_in(s->target_expr, name, variable);
        for (expr *arg : s->call_args) {
            rename_in(arg, name, variable);
        }
        for (const hb::ir::if_branch &branch : s->branches) {
            rename_in(branch.condition, name, variable);
            rename_to_variable(arena, branch.body, name, variable);
        }
        for (const hb::ir::case_choice &choice : s->cases) {
            rename_to_variable(arena, choice.body, name, variable);
        }
        rename_to_variable(arena, s->body, name, variable);
        if (s->kind == stmt_kind::assign && s->target == name) {
            s->target = variable;
            s->is_variable = true;
        }
    }
}

// A clocked process ends at the end of each reset branch and of the clocked one.
std::span<stmt *> with_copies(hb::common::arena &arena, const hb::ir::process &p,
                              std::string_view name, const amount &width, std::string_view variable,
                              bool needs_start)
{
    std::span<stmt *> body = p.body;
    if (!p.resets.empty()) {
        for (hb::ir::if_branch &branch : body.front()->branches) {
            if (is_assigned_in(branch.body, variable)) {
                branch.body = appended(arena, branch.body,
                                       copy_statement(arena, name, variable, width, false));
            }
        }
        return body;
    }
    std::vector<stmt *> out;
    if (needs_start) {
        out.push_back(copy_statement(arena, variable, name, width, true));
    }
    out.insert(out.end(), body.begin(), body.end());
    out.push_back(copy_statement(arena, name, variable, width, false));
    return hb::common::make_array<stmt *>(arena, out);
}

} // namespace hb::verilog
