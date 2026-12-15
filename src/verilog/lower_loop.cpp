// lower_loop.cpp - 'for': a VHDL loop when the step is constant, unrolled otherwise.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <format>

#include "verilog/loop.hpp"

namespace hb::verilog
{

namespace
{

// Whether any statement in `s` assigns `name`.
bool assigns(const stmt *s, std::string_view name)
{
    if (!s) {
        return false;
    }
    if (s->kind == stmt_kind::ASSIGN && s->target->text == name) {
        return true;
    }
    for (const stmt *inner : s->body) {
        if (assigns(inner, name)) {
            return true;
        }
    }
    for (const case_item &item : s->items) {
        if (assigns(item.body, name)) {
            return true;
        }
    }
    return assigns(s->then_body, name) || assigns(s->else_body, name);
}

} // namespace

// The variable a 'for' counts with, or nullptr after reporting what is wrong.
symbol *lowerer::loop_counter(const stmt &s)
{
    const expr &to = *s.start->target;
    symbol *counter = to.kind == expr_kind::NAME ? find(to.text) : nullptr;
    if (!counter || counter->is_memory || s.step->target->kind != expr_kind::NAME ||
        s.step->target->text != to.text) {
        error(s.loc, "a 'for' must start and step one integer variable or genvar");
        return nullptr;
    }
    if (!is_constant_expression(*s.start->value)) {
        error(s.loc, "a 'for' must start at a constant");
        return nullptr;
    }
    counter->is_loop_counter = true;
    return counter;
}

// The counter as a constant with a fixed value.
symbol lowerer::counter_value(const symbol &counter, long long value) const
{
    symbol s;
    s.kind = symbol_kind::LOCALPARAM;
    s.is_unrolled = true; // until a VHDL loop gives it a term
    s.name = counter.name;
    s.loc = counter.loc;
    s.is_signed = true;
    s.is_integer = true;
    s.width = constant_amount(32);
    s.value = constant_amount(value);
    return s;
}

// What depends on a parameter and is worked out here is only right for its default.
void lowerer::require_defaults(const expr *e)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME) {
        const symbol *s = find(e->text);
        if (s && s->is_vhdl_index) {
            error(e->loc, std::format("a loop inside the loop over '{}' can't be unrolled with "
                                      "bounds that use it",
                                      e->text));
        } else if (s && s->is_constant() && !s->value.is_constant()) {
            warn(e->loc,
                 std::format("this is worked out with the default of '{}'; elaboration fails "
                             "with any other value",
                             e->text),
                 "UNROLL");
            require(hb::ir::binary_op::EQ, s->value, constant_amount(s->value.value));
        }
    }
    for (const expr *child : {e->a, e->b, e->c}) {
        require_defaults(child);
    }
    for (const expr *child : e->args) {
        require_defaults(child);
    }
}

// 'i = i + size' or 'i = i - size' with a size no smaller than one for the default parameters.
bool lowerer::loop_step(const stmt &s, const expr *&size, bool &is_ascending)
{
    const expr &value = *s.step->value;
    if (value.kind != expr_kind::BINARY || (value.text != "+" && value.text != "-")) {
        return false;
    }
    auto is_counter = [&](const expr &e) {
        return e.kind == expr_kind::NAME && e.text == s.step->target->text;
    };
    is_ascending = value.text == "+";
    if (is_counter(*value.a)) {
        size = value.b;
    } else if (is_ascending && is_counter(*value.b)) {
        size = value.a;
    } else {
        return false;
    }
    return is_constant_expression(*size) && evaluate(*size).value >= 1;
}

hb::ir::expr *lowerer::integer_binary(hb::ir::binary_op op, hb::ir::expr *a, hb::ir::expr *b)
{
    auto *e = arena_.make<hb::ir::expr>();
    e->kind = hb::ir::expr_kind::BINARY;
    e->bop = op;
    e->a = a;
    e->b = b;
    return e;
}

// A step of one keeps the counter as the index. Any other counts the iterations instead, so
// that the bounds and the step may still depend on parameters.
void lowerer::count_iterations(const stmt &s, const amount &size, const amount &first,
                               const amount &last, vhdl_loop &out)
{
    using hb::ir::binary_op;
    amount span = out.is_ascending ? subtract(last, first) : subtract(first, last);
    out.index = unique_name(std::format("{}_step", s.step->target->text));
    out.first = constant_amount(0);
    if (span.is_constant() && size.is_constant()) {
        out.last = constant_amount(span.value < 0 ? -1 : span.value / size.value);
    } else {
        hb::ir::expr *divisor = amount_tree(size);
        if (!size.is_constant()) { // a zero step must still divide, in a branch never taken
            auto *call = arena_.make<hb::ir::expr>();
            call->kind = hb::ir::expr_kind::CALL;
            call->text = "$at_least_one";
            std::vector<hb::ir::expr *> args = {divisor};
            call->args = hb::common::make_array<hb::ir::expr *>(arena_, args);
            divisor = call;
        }
        hb::ir::expr *count = integer_binary(binary_op::DIV, amount_tree(add(span, size)), divisor);
        out.last_tree = integer_binary(binary_op::SUB, count, integer_constant(1));
    }
    auto *index = arena_.make<hb::ir::expr>();
    index->text = out.index;
    hb::ir::expr *offset = integer_binary(binary_op::MUL, index, amount_tree(size));
    hb::ir::expr *tree = offset;
    if (!out.is_ascending) {
        tree = integer_binary(binary_op::SUB, amount_tree(first), offset);
    } else if (!first.is_constant() || first.value != 0) {
        tree = integer_binary(binary_op::ADD, amount_tree(first), offset);
    }
    std::string key = std::format("(loop {})", out.index);
    atoms_[key] = {tree, first.value};
    out.counter.tree = tree;
    out.counter.value.terms = {{key, 1}};
}

// The VHDL loop for a 'for' with a constant step towards a constant bound.
bool lowerer::vhdl_loop_for(const stmt &s, const symbol &counter, vhdl_loop &out)
{
    const expr &test = *s.value;
    std::string_view name = s.step->target->text;
    const expr *size_of = nullptr;
    if (assigns(s.then_body, name) || !loop_step(s, size_of, out.is_ascending) ||
        test.kind != expr_kind::BINARY || test.a->kind != expr_kind::NAME || test.a->text != name ||
        !is_constant_expression(*test.b)) {
        return false;
    }
    bool is_strict = test.text == (out.is_ascending ? "<" : ">");
    if (!is_strict && test.text != (out.is_ascending ? "<=" : ">=")) {
        return false;
    }
    amount size = evaluate(*size_of);
    binding names(symbols_);
    names.bind(name, counter_value(counter, 0));
    amount first = evaluate(*s.start->value);
    amount last = evaluate(*test.b);
    if (is_strict) {
        last = add(last, constant_amount(out.is_ascending ? -1 : 1));
    }
    // Inside, the counter is a constant nobody knows: it stands for itself in widths.
    out.counter = counter_value(counter, first.value);
    out.counter.is_unrolled = false;
    out.counter.is_vhdl_index = true;
    if (size.is_constant() && size.value == 1) {
        out.index = counter.name;
        out.first = first;
        out.last = last;
        out.counter.value.terms = {{std::string(name), 1}};
    } else {
        count_iterations(s, size, first, last, out);
    }
    return true;
}

bool lowerer::lower_native_loop(const stmt &s, symbol &counter, std::vector<hb::ir::stmt *> &out,
                                process_use &use)
{
    vhdl_loop made;
    if (!vhdl_loop_for(s, counter, made)) {
        return false;
    }
    auto *loop = arena_.make<hb::ir::stmt>();
    loop->kind = hb::ir::stmt_kind::FOR_LOOP;
    loop->line = line_of(s.loc);
    loop->loop_var = made.index;
    loop->loop_ascending = made.index != counter.name || made.is_ascending;
    loop->loop_first = static_cast<int>(made.first.value);
    loop->loop_last = static_cast<int>(made.last.value);
    loop->loop_first_expr = made.first.is_constant() ? nullptr : amount_tree(made.first);
    loop->loop_last_expr = made.last_tree;
    if (!made.last_tree && !made.last.is_constant()) {
        loop->loop_last_expr = amount_tree(made.last);
    }
    binding names(symbols_);
    names.bind(s.start->target->text, made.counter);
    loop->body = lower_body(s.then_body, use);
    out.push_back(loop);
    return true;
}

// VHDL's own 'while' means the same. Synthesis needs its bounds fixed, as for the Verilog.
void lowerer::lower_while(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    auto *loop = arena_.make<hb::ir::stmt>();
    loop->kind = hb::ir::stmt_kind::WHILE_LOOP;
    loop->line = line_of(s.loc);
    loop->value = lower_condition(*s.value);
    loop->body = lower_body(s.then_body, use);
    out.push_back(loop);
}

// 'repeat (n)' is a loop over n turns whose index nothing reads.
void lowerer::lower_repeat(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    if (!is_constant_expression(*s.value)) {
        error(s.loc, "a 'repeat' count must be a constant");
        return;
    }
    amount count = evaluate(*s.value);
    auto *loop = arena_.make<hb::ir::stmt>();
    loop->kind = hb::ir::stmt_kind::FOR_LOOP;
    loop->line = line_of(s.loc);
    loop->loop_var = unique_name("turn");
    loop->loop_first = 1;
    loop->loop_last = static_cast<int>(count.value);
    loop->loop_last_expr = count.is_constant() ? nullptr : amount_tree(count);
    loop->body = lower_body(s.then_body, use);
    out.push_back(loop);
}

void lowerer::lower_for(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    symbol *counter = loop_counter(s);
    if (!counter || lower_native_loop(s, *counter, out, use)) {
        return;
    }
    unroll(s, [&](const stmt &body) { lower_statement(body, out, use); });
}

} // namespace hb::verilog
