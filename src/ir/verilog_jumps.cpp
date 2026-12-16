// verilog_jumps.cpp - `return`, `break` and `continue` as flags, for Verilog-2005 has none of them.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <format>

#include "common/arena.hpp"
#include "ir/verilog_lowerer.hpp"
#include "ir/walk.hpp"

namespace hb::ir
{

namespace
{

constexpr unsigned jump_return = 1;
constexpr unsigned jump_break = 2;
constexpr unsigned jump_continue = 4;

bool is_jump(const stmt &s)
{
    return s.kind == stmt_kind::RETURN_STMT || s.kind == stmt_kind::LOOP_BREAK ||
           s.kind == stmt_kind::LOOP_CONTINUE;
}

bool ends_with_jump(std::span<stmt *> body) { return !body.empty() && is_jump(*body.back()); }

void names_in(const expr *e, std::unordered_set<std::string_view> &out)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME) {
        out.insert(e->text);
    }
    for_each_child(*e, [&](const expr &child) { names_in(&child, out); });
}

} // namespace

// The state of one body being rewritten: the flags made so far, and the loops it is inside.
struct jump_state {
    std::string_view result;
    std::vector<signal> *locals = nullptr;
    std::string_view returned;
    std::vector<std::string_view> broke; // per enclosing loop, empty until used
    std::vector<std::string_view> continued;
    std::vector<std::string_view> flags;
};

std::string_view verilog_lowerer::jump_flag(jump_state &st, std::string_view &slot,
                                            std::string_view prefix)
{
    if (slot.empty()) {
        slot = store(std::format("hb_{}_{}", prefix, flag_count_++));
        signal flag;
        flag.name = slot;
        st.locals->push_back(flag);
        st.flags.push_back(slot);
    }
    return slot;
}

stmt *verilog_lowerer::flag_assign(std::string_view flag, bool value)
{
    expr *bit = make(expr_kind::BIT_CONST);
    bit->text = value ? "1" : "0";
    return assign_stmt(flag, bit);
}

// `if (every flag is clear) begin body end`
stmt *verilog_lowerer::flag_guard(const std::vector<std::string_view> &flags,
                                  const std::vector<stmt *> &body)
{
    expr *zero = make(expr_kind::BIT_CONST);
    zero->text = "0";
    expr *condition = nullptr;
    for (std::string_view flag : flags) {
        expr *clear = binary(binary_op::EQ, name_ref(flag), zero);
        condition = condition ? binary(binary_op::LOGICAL_AND, condition, clear) : clear;
    }
    stmt *guard = make_stmt(stmt_kind::IF_STMT);
    if_branch branch;
    branch.condition = condition;
    branch.body = hb::common::make_array<stmt *>(arena_, body);
    guard->branches = hb::common::make_array<if_branch>(arena_, std::vector<if_branch>{branch});
    return guard;
}

// The flags that the jumps in `mask` may have set, as seen from the current loop.
std::vector<std::string_view> verilog_lowerer::flags_of(const jump_state &st, unsigned mask)
{
    std::vector<std::string_view> flags;
    if ((mask & jump_return) != 0) {
        flags.push_back(st.returned);
    }
    if ((mask & jump_break) != 0 && !st.broke.empty()) {
        flags.push_back(st.broke.back());
    }
    if ((mask & jump_continue) != 0 && !st.continued.empty()) {
        flags.push_back(st.continued.back());
    }
    return flags;
}

std::vector<stmt *> verilog_lowerer::lower_loop(stmt &s, jump_state &st, unsigned &mask)
{
    st.broke.emplace_back();
    st.continued.emplace_back();
    unsigned inner_mask = 0;
    std::vector<stmt *> body = lower_list(s.body, st, inner_mask);
    std::string_view broke = st.broke.back();
    std::string_view continued = st.continued.back();
    st.broke.pop_back();
    st.continued.pop_back();

    std::vector<stmt *> iteration;
    if (!continued.empty()) {
        iteration.push_back(flag_assign(continued, false));
    }
    iteration.insert(iteration.end(), body.begin(), body.end());
    std::vector<std::string_view> stops;
    if (!broke.empty()) {
        stops.push_back(broke);
    }
    if ((inner_mask & jump_return) != 0) {
        stops.push_back(st.returned);
    }
    if (!stops.empty()) {
        iteration = {flag_guard(stops, iteration)};
    }
    auto *loop = arena_.make<stmt>(s);
    loop->body = hb::common::make_array<stmt *>(arena_, iteration);
    std::vector<stmt *> out;
    if (!broke.empty()) {
        out.push_back(flag_assign(broke, false));
    }
    out.push_back(loop);
    mask |= inner_mask & jump_return;
    return out;
}

// Lowers one `if` or `case`: its bodies, and the flags they may set.
stmt *verilog_lowerer::lower_branches(stmt &s, jump_state &st, unsigned &mask)
{
    auto *node = arena_.make<stmt>(s);
    std::vector<if_branch> branches(s.branches.begin(), s.branches.end());
    for (if_branch &b : branches) {
        b.body = hb::common::make_array<stmt *>(arena_, lower_list(b.body, st, mask));
    }
    std::vector<case_choice> cases(s.cases.begin(), s.cases.end());
    for (case_choice &c : cases) {
        c.body = hb::common::make_array<stmt *>(arena_, lower_list(c.body, st, mask));
    }
    node->branches = hb::common::make_array<if_branch>(arena_, branches);
    node->cases = hb::common::make_array<case_choice>(arena_, cases);
    return node;
}

std::vector<stmt *> verilog_lowerer::lower_list(std::span<stmt *> in, jump_state &st,
                                                unsigned &mask)
{
    std::vector<stmt *> out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        stmt *s = in[i];
        unsigned here = 0;
        switch (s->kind) {
        case stmt_kind::RETURN_STMT:
            out.push_back(assign_stmt(st.result, s->value));
            out.push_back(flag_assign(jump_flag(st, st.returned, "ret"), true));
            mask |= jump_return;
            return out;
        case stmt_kind::LOOP_BREAK:
            out.push_back(flag_assign(jump_flag(st, st.broke.back(), "brk"), true));
            mask |= jump_break;
            return out;
        case stmt_kind::LOOP_CONTINUE:
            out.push_back(flag_assign(jump_flag(st, st.continued.back(), "cont"), true));
            mask |= jump_continue;
            return out;
        case stmt_kind::IF_STMT:
        case stmt_kind::CASE_STMT: {
            stmt *node = lower_branches(*s, st, here);
            bool exits = s->kind == stmt_kind::IF_STMT && !s->branches.empty() &&
                         s->branches.back().condition && i + 1 < in.size() &&
                         std::all_of(s->branches.begin(), s->branches.end(),
                                     [](const if_branch &b) { return ends_with_jump(b.body); });
            if (exits) {
                // Every branch leaves, so the rest of the list is this `if`'s `else`.
                unsigned rest_mask = 0;
                std::vector<stmt *> rest = lower_list(in.subspan(i + 1), st, rest_mask);
                std::vector<if_branch> branches(node->branches.begin(), node->branches.end());
                if_branch otherwise;
                otherwise.body = hb::common::make_array<stmt *>(arena_, rest);
                branches.push_back(otherwise);
                node->branches = hb::common::make_array<if_branch>(arena_, branches);
                out.push_back(node);
                mask |= here | rest_mask;
                return out;
            }
            out.push_back(node);
            break;
        }
        case stmt_kind::FOR_LOOP: {
            std::vector<stmt *> loop = lower_loop(*s, st, here);
            out.insert(out.end(), loop.begin(), loop.end());
            break;
        }
        default:
            out.push_back(s);
            break;
        }
        mask |= here;
        if (here != 0 && i + 1 < in.size()) {
            unsigned rest_mask = 0;
            std::vector<stmt *> rest = lower_list(in.subspan(i + 1), st, rest_mask);
            mask |= rest_mask;
            out.push_back(flag_guard(flags_of(st, here), rest));
            return out;
        }
    }
    return out;
}

// `list` without the assignments to `dead` flags, which nothing reads.
std::span<stmt *> verilog_lowerer::prune_flags(std::span<stmt *> list,
                                               const std::unordered_set<std::string_view> &dead)
{
    std::vector<stmt *> kept;
    for (stmt *s : list) {
        if (s->kind == stmt_kind::ASSIGN && dead.contains(s->target)) {
            continue;
        }
        auto *node = arena_.make<stmt>(*s);
        std::vector<if_branch> branches(s->branches.begin(), s->branches.end());
        for (if_branch &b : branches) {
            b.body = prune_flags(b.body, dead);
        }
        std::vector<case_choice> cases(s->cases.begin(), s->cases.end());
        for (case_choice &c : cases) {
            c.body = prune_flags(c.body, dead);
        }
        node->branches = hb::common::make_array<if_branch>(arena_, branches);
        node->cases = hb::common::make_array<case_choice>(arena_, cases);
        node->body = prune_flags(s->body, dead);
        kept.push_back(node);
    }
    return hb::common::make_array<stmt *>(arena_, kept);
}

std::span<stmt *> verilog_lowerer::remove_jumps(std::span<stmt *> body,
                                                std::string_view result_name,
                                                std::vector<signal> &locals)
{
    bool any = false;
    for_each_stmt(body, [&](const stmt &s) { any = any || is_jump(s); });
    if (!any) {
        return body;
    }
    jump_state st;
    st.result = result_name;
    st.locals = &locals;
    unsigned mask = 0;
    std::vector<stmt *> out = lower_list(body, st, mask);
    std::span<stmt *> lowered = hb::common::make_array<stmt *>(arena_, out);

    std::unordered_set<std::string_view> read;
    for_each_stmt(lowered, [&](const stmt &s) {
        for (const if_branch &b : s.branches) {
            names_in(b.condition, read);
        }
    });
    std::unordered_set<std::string_view> dead;
    for (std::string_view flag : st.flags) {
        if (!read.contains(flag)) {
            dead.insert(flag);
        }
    }
    lowered = prune_flags(lowered, dead);
    locals.erase(std::remove_if(locals.begin(), locals.end(),
                                [&](const signal &l) { return dead.contains(l.name); }),
                 locals.end());
    if (!st.returned.empty() && !dead.contains(st.returned)) {
        std::vector<stmt *> first{flag_assign(st.returned, false)};
        first.insert(first.end(), lowered.begin(), lowered.end());
        lowered = hb::common::make_array<stmt *>(arena_, first);
    }
    return lowered;
}

} // namespace hb::ir
