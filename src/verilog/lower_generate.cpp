// lower_generate.cpp - generate blocks: kept as VHDL 'generate' where parameters decide.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>

#include "common/case.hpp"

#include <format>

#include "verilog/loop.hpp"

namespace hb::verilog
{

namespace
{

// The 'if' an 'else' branch consists of, when it is nothing else: 'else if'.
const item *chained_if(const generate_block *other)
{
    bool is_chain = other && other->name.empty() && other->items.size() == 1 &&
                    other->items[0].kind == item_kind::GENERATE_IF;
    return is_chain ? other->items.data() : nullptr;
}

} // namespace

// Whether a name in scope is `name` to VHDL, which ignores case, as written or as renamed.
bool lowerer::is_visible(std::string_view name) const
{
    std::string wanted = hb::common::to_lower(name);
    return std::ranges::any_of(symbols_, [&](const auto &entry) {
        return hb::common::to_lower(entry.first) == wanted ||
               hb::common::to_lower(entry.second.name) == wanted;
    });
}

// A block's own declarations get names of their own and belong to its region.
region_parts lowerer::lower_block(const generate_block &block, bool stays_a_block)
{
    region_parts parts;
    region_parts *outer = region_;
    region_ = &parts;
    binding names(symbols_);
    std::vector<std::string_view> made;
    for (const item &it : block.items) {
        if (it.kind == item_kind::PARAMETER && !it.param->is_local) {
            error(it.loc, "a generate block can't declare a 'parameter'; use 'localparam'");
        } else if (it.kind == item_kind::PARAMETER) {
            declare_parameter(*it.param, nullptr, &names);
        } else if (it.kind == item_kind::DECL) {
            const decl &d = *it.declaration;
            symbol s;
            s.kind = d.kind == net_kind::REG || d.kind == net_kind::INTEGER ? symbol_kind::VARIABLE
                                                                            : symbol_kind::NET;
            s.loc = d.loc;
            s.is_signed = d.is_signed;
            declare_range(s, d);
            // A block that stays one is a scope of its own: only hiding an outer name needs a
            // new one. A block that dissolves into its parent can't reuse any.
            bool is_hiding =
                options_.keeps_verilog ? symbols_.contains(d.name) : is_visible(d.name);
            if (stays_a_block && !is_hiding) {
                taken_.insert(hb::common::to_lower(d.name));
                s.name = d.name;
            } else {
                s.name = unique_name(d.name);
            }
            names.bind(d.name, s);
            made.push_back(d.name);
        }
    }
    lower_items(block.items);
    std::vector<hb::ir::signal> declared;
    for (std::string_view name : made) {
        const symbol &s = *find(name);
        if (!s.is_loop_counter || s.is_used) {
            declared.push_back(signal_of(s));
        }
    }
    parts.signals.insert(parts.signals.begin(), declared.begin(), declared.end());
    region_ = outer;
    return parts;
}

hb::ir::region lowerer::finish_region(const region_parts &parts)
{
    hb::ir::region out;
    out.signals = hb::common::make_array<hb::ir::signal>(arena_, parts.signals);
    out.localparams = hb::common::make_array<hb::ir::localparam>(arena_, parts.localparams);
    out.assigns = hb::common::make_array<hb::ir::concurrent_assign>(arena_, parts.assigns);
    out.processes = hb::common::make_array<hb::ir::process>(arena_, parts.processes);
    out.instances = hb::common::make_array<hb::ir::instance>(arena_, parts.instances);
    out.generates = hb::common::make_array<hb::ir::generate *>(arena_, parts.generates);
    return out;
}

// The block's statements go where the block stood.
void lowerer::append_region(const region_parts &made)
{
    auto append = [](auto &to, const auto &from) { to.insert(to.end(), from.begin(), from.end()); };
    append(region_->signals, made.signals);
    append(region_->localparams, made.localparams);
    append(region_->assigns, made.assigns);
    append(region_->processes, made.processes);
    append(region_->instances, made.instances);
    append(region_->generates, made.generates);
    append(region_->instance_outputs, made.instance_outputs);
    append(region_->generate_outputs, made.generate_outputs);
}

std::string_view lowerer::block_label(const generate_block &block)
{
    ++blocks_named_;
    return unique_name(block.name.empty() ? std::format("genblk{}", blocks_named_)
                                          : std::string(block.name));
}

// Conditions that no parameter decides pick their branch here; a bare block has none.
void lowerer::lower_generate_if(const item &it)
{
    const item *at = &it;
    while (at && at->value) {
        if (!is_constant_expression(*at->value)) {
            error(at->loc, "a generate condition must be a constant");
            return;
        }
        amount condition = evaluate(*at->value);
        if (!condition.is_constant()) {
            lower_generate_arms(*at);
            return;
        }
        if (condition.value != 0) {
            append_region(lower_block(*at->then_block));
            return;
        }
        const item *next = chained_if(at->else_block);
        if (!next && at->else_block) {
            append_region(lower_block(*at->else_block));
        }
        at = next;
    }
    if (at) {
        append_region(lower_block(*at->then_block));
    }
}

// 'if (a) .. else if (b) .. else ..' is one VHDL generate with several branches.
void lowerer::lower_generate_arms(const item &first)
{
    std::vector<hb::ir::generate_arm> arms;
    std::set<std::string_view> driven;
    auto add = [&](const generate_block &block, hb::ir::expr *condition) {
        region_parts parts = lower_block(block, true);
        driven.merge(check_drivers(parts, true));
        hb::ir::generate_arm arm;
        if (!arms.empty() && block.name != first.then_block->name) {
            arm.label = block.name;
        }
        arm.condition = condition;
        arm.body = finish_region(parts);
        arms.push_back(arm);
    };
    std::string_view label = block_label(*first.then_block);
    for (const item *at = &first; at; at = chained_if(at->else_block)) {
        if (!is_constant_expression(*at->value)) {
            error(at->loc, "a generate condition must be a constant");
            return;
        }
        add(*at->then_block, integer_tree(*at->value));
        if (at->else_block && !chained_if(at->else_block)) {
            add(*at->else_block, nullptr);
        }
    }
    auto *g = arena_.make<hb::ir::generate>();
    g->label = label;
    g->arms = hb::common::make_array<hb::ir::generate_arm>(arena_, arms);
    g->line = line_of(first.loc);
    region_->generates.push_back(g);
    region_->generate_outputs.insert(region_->generate_outputs.end(), driven.begin(), driven.end());
}

void lowerer::lower_generate_for(const item &it)
{
    const stmt &loop = *it.loop;
    symbol *counter = loop_counter(loop);
    if (!counter) {
        return;
    }
    std::string_view name = loop.start->target->text;
    vhdl_loop made;
    stmt head = loop;
    stmt body;
    head.then_body = &body; // the loop's body is a generate block, which assigns no counter
    if (!vhdl_loop_for(head, *counter, made)) {
        unroll(head, [&](const stmt &) { append_region(lower_block(*it.then_block)); });
        return;
    }
    auto *g = arena_.make<hb::ir::generate>();
    g->label = block_label(*it.then_block);
    g->genvar = made.index;
    g->first =
        made.first.is_constant() ? integer_constant(made.first.value) : amount_tree(made.first);
    g->last = made.last_tree;
    if (!g->last) {
        g->last =
            made.last.is_constant() ? integer_constant(made.last.value) : amount_tree(made.last);
    }
    g->ascending = made.index != counter->name || made.is_ascending;
    g->line = line_of(it.loc);
    binding names(symbols_);
    names.bind(name, made.counter);
    region_parts parts = lower_block(*it.then_block, true);
    std::set<std::string_view> driven = check_drivers(parts, true);
    region_->generate_outputs.insert(region_->generate_outputs.end(), driven.begin(), driven.end());
    hb::ir::generate_arm arm;
    arm.body = finish_region(parts);
    std::vector<hb::ir::generate_arm> arms = {arm};
    g->arms = hb::common::make_array<hb::ir::generate_arm>(arena_, arms);
    region_->generates.push_back(g);
}

} // namespace hb::verilog
