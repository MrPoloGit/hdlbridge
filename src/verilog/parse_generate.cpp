// parse_generate.cpp - generate constructs, functions and tasks.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/parser.hpp"

#include <format>

namespace hb::verilog
{

namespace
{

constexpr int max_nesting = 100;

} // namespace

// 'generate' only brackets; 'if', 'for' and 'begin' generate with or without it.
bool parser::parse_generate_item(std::vector<item> &items)
{
    item it;
    it.loc = here();
    if (at("generate") || at("endgenerate")) {
        next();
        return true;
    }
    if (at("function") || at("task")) {
        parse_routine(items);
        return true;
    }
    if (accept("genvar")) {
        for (bool again = true; again; again = accept(",")) {
            it.kind = item_kind::GENVAR;
            it.loc = here();
            it.name = expect_name();
            items.push_back(it);
        }
        expect(";");
        return true;
    }
    if (accept("if")) {
        it.kind = item_kind::GENERATE_IF;
        expect("(");
        it.value = parse_expression();
        expect(")");
        it.then_block = parse_generate_block();
        if (accept("else")) {
            it.else_block = parse_generate_block();
        }
    } else if (accept("for")) {
        it.kind = item_kind::GENERATE_FOR;
        auto *loop = arena_.make<stmt>();
        loop->kind = stmt_kind::FOR;
        loop->loc = it.loc;
        expect("(");
        loop->start = parse_loop_assignment();
        expect(";");
        loop->value = parse_expression();
        expect(";");
        loop->step = parse_loop_assignment();
        expect(")");
        it.loop = loop;
        it.then_block = parse_generate_block();
    } else if (at("begin")) {
        it.kind = item_kind::GENERATE_BLOCK;
        it.then_block = parse_generate_block();
    } else if (at("case")) {
        parse_case_generate(items);
        return true;
    } else {
        return false;
    }
    items.push_back(it);
    return true;
}

// 'case' generate is read as the 'if .. else if ..' chain it means.
void parser::parse_case_generate(std::vector<item> &items)
{
    location loc = here();
    next();
    expect("(");
    expr *selector = parse_expression();
    expect(")");
    std::vector<item> arms;
    generate_block *fallback = nullptr;
    while (!at("endcase") && !at("endmodule") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        item arm;
        arm.kind = item_kind::GENERATE_IF;
        arm.loc = here();
        if (accept("default")) {
            accept(":");
            fallback = parse_generate_block();
        } else {
            for (bool again = true; again; again = accept(",")) {
                expr *value = parse_expression();
                expr *test = make(expr_kind::BINARY, arm.loc, "==", selector, value);
                arm.value =
                    arm.value ? make(expr_kind::BINARY, arm.loc, "||", arm.value, test) : test;
            }
            expect(":");
            arm.then_block = parse_generate_block();
            arms.push_back(arm);
        }
        if (pos_ == before) {
            next();
        }
    }
    expect("endcase");
    if (arms.empty()) {
        if (fallback) {
            item only;
            only.kind = item_kind::GENERATE_BLOCK;
            only.loc = loc;
            only.then_block = fallback;
            items.push_back(only);
        }
        return;
    }
    for (std::size_t i = arms.size(); i-- > 0;) {
        arms[i].else_block = fallback;
        if (i > 0) {
            fallback = arena_.make<generate_block>();
            std::vector<item> only = {arms[i]};
            fallback->items = hb::common::make_array<item>(arena_, only);
        }
    }
    items.push_back(arms.front());
}

// 'begin [: name] items end', or one item alone.
generate_block *parser::parse_generate_block()
{
    auto *block = arena_.make<generate_block>();
    std::vector<item> items;
    if (++depth_ > max_nesting) {
        error("generate blocks are nested too deeply");
        skip_statement();
    } else if (accept("begin")) {
        if (accept(":")) {
            block->name = expect_name();
        }
        while (!at("end") && !at("endmodule") && peek().kind != token_kind::END) {
            std::size_t before = pos_;
            parse_item(items);
            if (pos_ == before) {
                next();
            }
        }
        expect("end");
    } else if (!accept(";")) {
        parse_item(items);
    }
    --depth_;
    block->items = hb::common::make_array<item>(arena_, items);
    return block;
}

// 'input a, b;' inside the body, or a local 'reg' or 'integer'.
void parser::parse_routine_declaration(std::vector<decl *> &ports, std::vector<decl *> &locals)
{
    decl prefix = parse_declaration_prefix();
    for (bool again = true; again; again = accept(",")) {
        auto *d = arena_.make<decl>(prefix);
        d->loc = here();
        d->name = expect_name();
        d->unpacked = parse_range();
        (d->dir == direction::NONE ? locals : ports).push_back(d);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

// The '(input a, input [3:0] b)' form; a name without a direction repeats the one before.
void parser::parse_routine_ports(std::vector<decl *> &ports)
{
    decl previous;
    while (!at(")") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        if (at("input") || at("output") || at("inout")) {
            previous = parse_declaration_prefix();
        }
        auto *d = arena_.make<decl>(previous);
        d->loc = here();
        d->name = expect_name();
        ports.push_back(d);
        if (!accept(",") || pos_ == before) {
            break;
        }
    }
    expect(")");
}

void parser::parse_routine(std::vector<item> &items)
{
    auto *sub = arena_.make<routine>();
    sub->loc = here();
    sub->is_function = next().text == "function";
    accept("automatic");
    std::vector<decl *> ports;
    std::vector<decl *> locals;
    if (sub->is_function) {
        sub->result = arena_.make<decl>();
        sub->result->kind = accept("integer") ? net_kind::INTEGER : net_kind::REG;
        sub->result->is_signed = accept("signed") || sub->result->kind == net_kind::INTEGER;
        sub->result->packed = parse_range();
    }
    sub->name = expect_name();
    if (sub->result) {
        sub->result->name = sub->name;
        sub->result->loc = sub->loc;
    }
    if (accept("(")) {
        parse_routine_ports(ports);
    }
    expect(";");
    while (at("input") || at("output") || at("inout") || at("reg") || at("integer")) {
        parse_routine_declaration(ports, locals);
    }
    std::string_view closing = sub->is_function ? "endfunction" : "endtask";
    sub->body = at(closing) ? nullptr : parse_statement();
    locals.insert(locals.end(), block_locals_.begin(), block_locals_.end()); // of named blocks
    block_locals_.clear();
    if (!accept(closing)) {
        error(std::format("expected '{}' before '{}'; only one statement may follow the "
                          "declarations, so wrap several in 'begin .. end'",
                          closing, peek().text));
        while (peek().kind != token_kind::END && !at("endmodule") && !accept(closing)) {
            next();
        }
    }
    sub->ports = hb::common::make_array<decl *>(arena_, ports);
    sub->locals = hb::common::make_array<decl *>(arena_, locals);
    item it;
    it.kind = item_kind::ROUTINE;
    it.loc = sub->loc;
    it.sub = sub;
    items.push_back(it);
}

} // namespace hb::verilog
