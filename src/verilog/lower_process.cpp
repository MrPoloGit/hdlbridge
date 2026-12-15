// lower_process.cpp - 'always' blocks: what kind of process, and signals or variables.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

#include "verilog/process_analysis.hpp"

namespace hb::verilog
{

namespace
{

const stmt *unwrap(const stmt *s)
{
    while (s && s->kind == stmt_kind::BLOCK && s->body.size() == 1) {
        s = s->body.front();
    }
    return s;
}

// Whether `condition` is true exactly while `signal` is at the level `edge` leads to.
bool tests_reset(const expr &condition, std::string_view signal, edge_kind edge)
{
    bool is_high = edge == edge_kind::POSEDGE;
    if (condition.kind == expr_kind::NAME) {
        return is_high && condition.text == signal;
    }
    if (condition.kind == expr_kind::UNARY && (condition.text == "!" || condition.text == "~")) {
        return !is_high && condition.a->kind == expr_kind::NAME && condition.a->text == signal;
    }
    if (condition.kind == expr_kind::BINARY && condition.text == "==" &&
        condition.a->kind == expr_kind::NAME && condition.a->text == signal &&
        condition.b->kind == expr_kind::NUMBER) {
        return condition.b->bits.back() == (is_high ? '1' : '0');
    }
    return false;
}

} // namespace

// With asynchronous resets the block must be 'if (reset) .. else ..', one test per reset; the
// edge left over is the clock.
bool lowerer::lower_clocked(const item &it, hb::ir::process &p, process_use &use)
{
    std::vector<event> waiting(it.events.begin(), it.events.end());
    for (const event &e : waiting) {
        const symbol *s = e.signal->kind == expr_kind::NAME ? find(e.signal->text) : nullptr;
        if (!s || s->width.value != 1) {
            error(e.signal->loc, "a clock or reset must be a one-bit signal");
            return false;
        }
    }
    std::vector<hb::ir::async_control> resets;
    std::vector<hb::ir::if_branch> branches;
    const stmt *body = it.body;
    while (waiting.size() > 1) {
        body = unwrap(body);
        auto reset = waiting.end();
        if (body && body->kind == stmt_kind::IF) {
            reset = std::find_if(waiting.begin(), waiting.end(), [&](const event &e) {
                return tests_reset(*body->value, e.signal->text, e.edge);
            });
        }
        if (reset == waiting.end()) {
            error(it.loc, "with more than one edge, the block must start with 'if (reset)' "
                          "testing each asynchronous reset in turn");
            return false;
        }
        bool is_high = reset->edge == edge_kind::POSEDGE;
        resets.push_back({find(reset->signal->text)->name,
                          is_high ? hb::ir::clock_edge::POS : hb::ir::clock_edge::NEG});
        waiting.erase(reset);
        hb::ir::if_branch branch;
        branch.condition = lower_condition(*body->value);
        branch.body = lower_body(body->then_body, use);
        branch.line = line_of(body->loc);
        branches.push_back(branch);
        body = body->else_body;
    }
    p.kind = hb::ir::process_kind::FF;
    p.clock = find(waiting.front().signal->text)->name;
    p.edge = waiting.front().edge == edge_kind::POSEDGE ? hb::ir::clock_edge::POS
                                                        : hb::ir::clock_edge::NEG;
    if (branches.empty()) {
        p.body = lower_body(body, use);
        return true;
    }
    hb::ir::if_branch clocked;
    clocked.body = lower_body(body, use);
    clocked.line = body ? line_of(body->loc) : 0;
    branches.push_back(clocked);
    auto *chain = arena_.make<hb::ir::stmt>();
    chain->kind = hb::ir::stmt_kind::IF_STMT;
    chain->branches = hb::common::make_array<hb::ir::if_branch>(arena_, branches);
    std::vector<hb::ir::stmt *> only = {chain};
    p.body = hb::common::make_array<hb::ir::stmt *>(arena_, only);
    p.resets = hb::common::make_array<hb::ir::async_control>(arena_, resets);
    return true;
}

// A temporary this process made isn't the design's signal, so it is no latch of the design.
void lowerer::forget_temporaries(std::set<std::string_view> &names) const
{
    for (const hb::ir::signal &local : process_locals_) {
        names.erase(local.name);
    }
    for (const hb::ir::procedure *made : process_procedures_) {
        for (const hb::ir::signal &local : made->locals) {
            names.erase(local.name);
        }
        for (const hb::ir::param &param : made->params) {
            names.erase(param.name);
        }
    }
}

void lowerer::lower_combinational(const item &it, hb::ir::process &p, process_use &use)
{
    p.kind = hb::ir::process_kind::COMB;
    p.body = lower_body(it.body, use);
    std::set<std::string_view> latched = latched_signals(p.body);
    forget_temporaries(latched);
    if (!latched.empty()) {
        p.kind = hb::ir::process_kind::LATCH;
        std::string names;
        for (std::string_view name : latched) {
            names += std::format("{}'{}'", names.empty() ? "" : ", ", name);
        }
        if (options_.error_on_latch) {
            error(it.loc, std::format("--opt latch=error: {} keeps its value on some path", names));
        }
        warn(it.loc, std::format("{} keeps its value on some path, which makes a latch", names),
             "LATCH");
    }
    if (it.is_star) {
        return;
    }
    std::set<std::string_view> listed;
    for (const event &e : it.events) {
        if (e.signal->kind == expr_kind::NAME) {
            listed.insert(e.signal->text);
        }
    }
    for (std::string_view name : read_signals(p.body)) {
        const symbol *s = find(name);
        if (s && !s->is_constant() && !listed.contains(name) && !use.blocking.contains(name)) {
            warn(it.loc,
                 std::format("'{}' is read but not in the sensitivity list; it is converted as "
                             "synthesis reads it, sensitive to everything",
                             name),
                 "SENSITIVITY");
        }
    }
}

// A signal that is read again after a blocking write needs a variable: VHDL signals only change
// after the process stops.
void lowerer::use_variables(hb::ir::process &p, const process_use &use)
{
    for (std::string_view name : use.blocking) {
        if (use.nonblocking.contains(name)) {
            error(module_.loc, std::format("'{}' is assigned with both '=' and '<='", name));
            continue;
        }
        access_order order = accesses(p.body, name);
        if (!order.reads_after_write) {
            continue;
        }
        const symbol &s = *find(name);
        if (s.is_memory) {
            error(s.loc, std::format("memory '{}' is read after a blocking write, which isn't "
                                     "supported",
                                     name));
            continue;
        }
        hb::ir::signal variable;
        variable.name = unique_name(std::format("{}_v", name));
        variable.kind = ir_type(s);
        if (auto init = initial_values_.find(name); init != initial_values_.end()) {
            std::vector<hb::ir::expr *> values = {init->second};
            variable.init_values = hb::common::make_array<hb::ir::expr *>(arena_, values);
        }
        process_locals_.push_back(variable);
        bool is_clocked = p.kind == hb::ir::process_kind::FF;
        bool needs_start =
            !is_clocked && (order.reads_before_assigned || !order.is_always_assigned);
        rename_to_variable(arena_, p.body, name, variable.name);
        p.body = with_copies(arena_, p, name, s.width, variable.name, needs_start);
    }
}

void lowerer::lower_always(const item &it)
{
    std::size_t edges = static_cast<std::size_t>(
        std::count_if(it.events.begin(), it.events.end(),
                      [](const event &e) { return e.edge != edge_kind::LEVEL; }));
    if (edges != 0 && edges != it.events.size()) {
        error(it.loc, "an 'always' can't mix edges and levels");
        return;
    }
    hb::ir::process p;
    p.line = line_of(it.loc);
    process_use use;
    process_locals_.clear();
    procedures_.clear();
    process_procedures_.clear();
    std::size_t errors = diagnostics_.error_count();
    is_clocked_ = edges != 0;
    if (is_clocked_) {
        if (!lower_clocked(it, p, use)) {
            return;
        }
    } else {
        lower_combinational(it, p, use);
    }
    if (errors == diagnostics_.error_count()) {
        use_variables(p, use);
    }
    p.locals = hb::common::make_array<hb::ir::signal>(arena_, process_locals_);
    p.procedures = hb::common::make_array<hb::ir::procedure *>(arena_, process_procedures_);
    region_->processes.push_back(p);
}

} // namespace hb::verilog
