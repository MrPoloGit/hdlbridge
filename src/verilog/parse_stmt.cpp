// parse_stmt.cpp - procedural statements.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/parser.hpp"

#include <algorithm>
#include <cstring>
#include <format>

#include "common/case.hpp"

namespace hb::verilog
{

namespace
{

constexpr int max_nesting = 200;

void rename(expr *e, std::string_view from, std::string_view to)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME && e->text == from) {
        e->text = to;
    }
    for (expr *child : {e->a, e->b, e->c}) {
        rename(child, from, to);
    }
    for (expr *child : e->args) {
        rename(child, from, to);
    }
}

// Every use of a variable in the statements under `s`; a task's own name isn't one.
void rename(stmt *s, std::string_view from, std::string_view to)
{
    if (!s) {
        return;
    }
    if (s->kind != stmt_kind::TASK_CALL) {
        rename(s->target, from, to);
    }
    rename(s->value, from, to);
    for (expr *arg : s->args) {
        rename(arg, from, to);
    }
    for (stmt *child : {s->start, s->step, s->then_body, s->else_body}) {
        rename(child, from, to);
    }
    for (stmt *child : s->body) {
        rename(child, from, to);
    }
    for (const case_item &choice : s->items) {
        for (expr *value : choice.values) {
            rename(value, from, to);
        }
        rename(choice.body, from, to);
    }
}

using hb::common::to_lower;

} // namespace

stmt *parser::parse_statement()
{
    stmt *s = nullptr;
    if (++depth_ > max_nesting) {
        error("statements are nested too deeply");
        skip_statement();
    } else if (stmt *own = is_sv() ? parse_sv_statement() : nullptr; own != nullptr) {
        s = own;
    } else if (at("begin")) {
        s = parse_block();
    } else if (at("if")) {
        s = parse_if();
    } else if (at("case") || at("casez") || at("casex")) {
        bool is_full_case = peek().is_full_case;
        std::string_view word = next().text;
        case_kind kind = case_kind::EXACT;
        if (word == "casez") {
            kind = case_kind::Z;
        } else if (word == "casex") {
            kind = case_kind::X;
        }
        s = parse_case(kind);
        s->is_full_case = is_full_case;
    } else if (at("for")) {
        s = parse_for();
    } else if (at("while") || at("repeat")) {
        s = parse_while(at("while") ? stmt_kind::WHILE : stmt_kind::REPEAT);
    } else if (at("forever") || at("wait") || at("disable") || at("force") || at("release") ||
               at("fork") || at("#") || at("@") || at("->")) {
        error(std::format("'{}' isn't supported yet in a procedural block", peek().text));
        skip_statement();
    } else if (peek().kind == token_kind::SYSTEM_NAME) {
        s = parse_system_task();
    } else if (!accept(";")) {
        s = parse_assignment();
    }
    --depth_;
    if (!s) {
        s = arena_.make<stmt>();
        s->loc = here();
    }
    return s;
}

stmt *parser::parse_block()
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::BLOCK;
    s->loc = here();
    next();
    if (accept(":")) {
        s->name = expect_name();
    }
    std::vector<decl *> locals;
    if (!is_sv() && (at("reg") || at("integer")) && s->name.empty()) {
        error("a block needs a name, as in 'begin : name', to declare variables");
    }
    while (!is_sv() && (at("reg") || at("integer"))) {
        parse_block_declaration(locals);
    }
    while (is_sv() && (at("automatic") || at_data_type())) {
        parse_sv_locals(locals);
    }
    std::vector<stmt *> body;
    while (!at("end") && !at("endmodule") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        body.push_back(parse_statement());
        if (pos_ == before) {
            next();
        }
    }
    expect("end");
    accept_label();
    s->body = hb::common::make_array<stmt *>(arena_, body);
    hoist_locals(*s, locals);
    return s;
}

void parser::parse_block_declaration(std::vector<decl *> &locals)
{
    decl prefix = parse_declaration_prefix();
    for (bool again = true; again; again = accept(",")) {
        auto *d = arena_.make<decl>(prefix);
        d->loc = here();
        d->name = expect_name();
        d->unpacked = parse_range();
        for (const decl *other : locals) {
            if (other->name == d->name) {
                error(std::format("'{}' is declared more than once", d->name));
            }
        }
        if (at("=")) {
            error("a variable declared in a block can't have a starting value");
            skip_statement();
            return;
        }
        locals.push_back(d);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

void parser::hoist_locals(stmt &block, std::vector<decl *> &locals)
{
    for (decl *d : locals) {
        std::string_view name = hoisted_name(block.name, d->name);
        rename(&block, d->name, name);
        d->name = name;
        block_locals_.push_back(d);
    }
}

// 'block_local', or with a number: a name nothing in the sources uses, in any case.
std::string_view parser::hoisted_name(std::string_view block, std::string_view local)
{
    if (names_.empty()) {
        for (const token &t : tokens_) {
            if (t.kind == token_kind::IDENTIFIER) {
                names_.insert(to_lower(t.text));
            }
        }
    }
    std::string base = std::format("{}_{}", block.empty() ? "block" : block, local);
    std::string name = base;
    for (int i = 2; !names_.insert(to_lower(name)).second; ++i) {
        name = std::format("{}_{}", base, i);
    }
    char *copy = arena_.allocate_bytes(name.size(), 1);
    std::copy(name.begin(), name.end(), copy);
    return {copy, name.size()};
}

stmt *parser::parse_if()
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::IF;
    s->loc = here();
    next();
    expect("(");
    s->value = parse_expression();
    expect(")");
    s->then_body = parse_statement();
    if (accept("else")) {
        s->else_body = parse_statement();
    }
    return s;
}

stmt *parser::parse_case(case_kind matching)
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::CASE;
    s->matching = matching;
    s->loc = here();
    expect("(");
    s->value = parse_expression();
    expect(")");
    s->is_inside = is_sv() && accept("inside");
    std::vector<case_item> items;
    while (!at("endcase") && !at("endmodule") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        case_item item;
        item.loc = here();
        std::vector<expr *> values;
        if (accept("default")) {
            accept(":");
        } else {
            for (bool again = true; again; again = accept(",")) {
                location at_value = here();
                if (s->is_inside && accept("[")) {
                    expr *low = parse_expression();
                    expect(":");
                    expr *high = parse_expression();
                    expect("]");
                    values.push_back(make(expr_kind::RANGE, at_value, {}, low, high));
                } else {
                    values.push_back(parse_expression());
                }
            }
            expect(":");
        }
        item.values = hb::common::make_array<expr *>(arena_, values);
        item.body = parse_statement();
        items.push_back(item);
        if (pos_ == before) {
            next();
        }
    }
    expect("endcase");
    accept_label();
    s->items = hb::common::make_array<case_item>(arena_, items);
    return s;
}

stmt *parser::parse_assignment()
{
    if (stmt *step = parse_prefix_step()) {
        if (!expect(";")) {
            skip_statement();
        }
        return step;
    }
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::ASSIGN;
    s->loc = here();
    s->target = parse_lvalue();
    if (stmt *update = parse_update(s->target, s->loc)) {
        if (!expect(";")) {
            skip_statement();
        }
        return update;
    }
    if ((s->target->kind == expr_kind::NAME || s->target->kind == expr_kind::CALL) && accept(";")) {
        s->kind = stmt_kind::TASK_CALL;
        s->name = s->target->text;
        s->args = s->target->args;
        return s;
    }
    if (accept("=")) {
        s->is_blocking = true;
    } else if (!accept("<=")) {
        error(std::format("expected '=' or '<=' before '{}'", peek().text));
        skip_statement();
        return nullptr;
    }
    if (at("#") || at("@")) {
        error("delays and event controls inside an assignment aren't supported");
        skip_statement();
        return nullptr;
    }
    s->value = parse_expression();
    if (!expect(";")) {
        skip_statement();
    }
    return s;
}

// System tasks print or stop a simulation; the lowering drops them with a warning.
stmt *parser::parse_system_task()
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::SYSTEM_TASK;
    s->loc = here();
    s->name = next().text;
    std::vector<expr *> args;
    if (accept("(")) {
        while (!at(")") && !at(";") && peek().kind != token_kind::END) {
            args.push_back(at(",") ? make(expr_kind::NAME, here()) : parse_expression());
            if (!accept(",")) {
                break;
            }
        }
        expect(")");
    }
    s->args = hb::common::make_array<expr *>(arena_, args);
    if (!expect(";")) {
        skip_statement();
    }
    return s;
}

// 'i = 0' or 'i = i + 1' inside 'for (..)'.
stmt *parser::parse_loop_assignment()
{
    if (stmt *step = parse_prefix_step()) {
        return step;
    }
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::ASSIGN;
    s->loc = here();
    s->is_blocking = true;
    s->target = parse_lvalue();
    if (stmt *update = parse_update(s->target, s->loc)) {
        return update;
    }
    expect("=");
    s->value = parse_expression();
    return s;
}

// 'while (condition) body' or 'repeat (count) body'.
stmt *parser::parse_while(stmt_kind kind)
{
    auto *s = arena_.make<stmt>();
    s->kind = kind;
    s->loc = here();
    next();
    expect("(");
    s->value = parse_expression();
    expect(")");
    s->then_body = parse_statement();
    return s;
}

stmt *parser::parse_for()
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::FOR;
    s->loc = here();
    next();
    expect("(");
    // 'for (int i = 0; ..)': the counter is the loop's own, hoisted like a block's variable.
    std::vector<decl *> counter;
    if (is_sv() && at_data_type()) {
        auto *d = arena_.make<decl>(parse_sv_prefix());
        d->kind = net_kind::REG;
        d->loc = here();
        d->name = peek().text; // the start assignment reads it too
        check_name(peek());
        counter.push_back(d);
    }
    s->start = parse_loop_assignment();
    expect(";");
    s->value = parse_expression();
    expect(";");
    s->step = parse_loop_assignment();
    expect(")");
    s->then_body = parse_statement();
    if (!counter.empty()) {
        std::string_view name = hoisted_name("for", counter.front()->name);
        rename(s, counter.front()->name, name);
        counter.front()->name = name;
        block_locals_.push_back(counter.front());
    }
    return s;
}

} // namespace hb::verilog
