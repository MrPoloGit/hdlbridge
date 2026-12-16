// parser.cpp - modules and their items.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/parser.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace hb::verilog
{

namespace
{

struct unsupported_item {
    std::string_view keyword;
    std::string_view closing; // empty: the item ends at ';'
};

constexpr std::array<unsupported_item, 4> unsupported_items = {{
    {"specify", "endspecify"},
    {"defparam", ""},
    {"tri", ""},
    {"event", ""},
}};

} // namespace

parser::parser(const std::vector<token> &tokens, hb::common::arena &arena,
               hb::common::diagnostic_engine &diagnostics)
    : tokens_(tokens), arena_(arena), diagnostics_(diagnostics)
{
}

const token &parser::peek(std::size_t ahead) const
{
    return tokens_[std::min(pos_ + ahead, tokens_.size() - 1)];
}

const token &parser::next()
{
    const token &t = peek();
    pos_ = std::min(pos_ + 1, tokens_.size() - 1);
    return t;
}

bool parser::at(std::string_view text, std::size_t ahead) const
{
    const token &t = peek(ahead);
    return (t.kind == token_kind::PUNCT || (t.kind == token_kind::IDENTIFIER && !t.is_escaped)) &&
           t.text == text;
}

bool parser::accept(std::string_view text)
{
    if (!at(text)) {
        return false;
    }
    next();
    return true;
}

bool parser::expect(std::string_view text)
{
    if (accept(text)) {
        return true;
    }
    error(std::format("expected '{}' before '{}'", text, peek().text));
    return false;
}

std::string_view parser::expect_name()
{
    if (peek().kind == token_kind::IDENTIFIER) {
        return next().text;
    }
    error(std::format("expected a name before '{}'", peek().text));
    return {};
}

location parser::here() const
{
    const token &t = peek();
    return {t.file, t.line, t.column};
}

void parser::error(std::string message)
{
    const token &t = peek();
    diagnostics_.report(hb::common::severity::ERROR, {std::string(t.file), t.line, t.column},
                        std::move(message));
}

// Error recovery: moves past the next ';', stopping short of 'end' and 'endmodule'.
void parser::skip_statement()
{
    while (peek().kind != token_kind::END && !at("endmodule") && !at("end")) {
        if (next().text == ";") {
            return;
        }
    }
}

std::vector<module_decl *> parser::parse_source()
{
    std::vector<module_decl *> modules;
    while (peek().kind != token_kind::END) {
        if (peek().kind == token_kind::DIRECTIVE) {
            has_no_implicit_nets_ = next().text == "nettype_none";
        } else if (at("module") || at("macromodule")) {
            modules.push_back(parse_module());
        } else {
            error(std::format("expected 'module' before '{}'", peek().text));
            next();
            while (peek().kind != token_kind::END && !at("module")) {
                next();
            }
        }
    }
    return modules;
}

expr *parser::parse_value()
{
    expr *value = parse_expression();
    if (peek().kind != token_kind::END) {
        error(std::format("unexpected '{}' after the value", peek().text));
        return nullptr;
    }
    return value;
}

module_decl *parser::parse_module()
{
    auto *m = arena_.make<module_decl>();
    m->loc = here();
    m->has_no_implicit_nets = has_no_implicit_nets_;
    next();
    m->name = expect_name();
    std::vector<item> items;
    std::vector<std::string_view> order;
    if (accept("#")) {
        parse_header_parameters(items);
    }
    if (accept("(")) {
        parse_port_list(items, order);
    }
    expect(";");
    while (!at("endmodule") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        parse_item(items);
        if (pos_ == before) {
            next();
        }
    }
    expect("endmodule");
    m->items = hb::common::make_array<item>(arena_, items);
    m->port_order = hb::common::make_array<std::string_view>(arena_, order);
    return m;
}

void parser::parse_header_parameters(std::vector<item> &items)
{
    if (!expect("(")) {
        return;
    }
    while (!at(")") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        accept("parameter");
        parse_parameters(items, false, true);
        if (!accept(",") && pos_ == before) {
            break;
        }
    }
    expect(")");
}

// Either 'a, b, c' or full declarations; a name without a direction repeats the one before.
void parser::parse_port_list(std::vector<item> &items, std::vector<std::string_view> &order)
{
    decl previous;
    while (!at(")") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        if (at("input") || at("output") || at("inout")) {
            previous = parse_declaration_prefix();
        }
        location loc = here();
        std::string_view name = expect_name();
        order.push_back(name);
        if (previous.dir != direction::NONE) {
            auto *d = arena_.make<decl>(previous);
            d->name = name;
            d->loc = loc;
            d->init = accept("=") ? parse_expression() : nullptr;
            item it;
            it.loc = loc;
            it.declaration = d;
            items.push_back(it);
        }
        if (!accept(",") || pos_ == before) {
            break;
        }
    }
    expect(")");
}

bool parser::parse_unsupported_item()
{
    for (const unsupported_item &u : unsupported_items) {
        if (!at(u.keyword)) {
            continue;
        }
        error(std::format("'{}' isn't supported yet", u.keyword));
        if (u.closing.empty()) {
            skip_statement();
            return true;
        }
        while (peek().kind != token_kind::END && !at("endmodule") && !accept(u.closing)) {
            next();
        }
        return true;
    }
    return false;
}

void parser::parse_item(std::vector<item> &items)
{
    if (peek().kind == token_kind::DIRECTIVE) {
        has_no_implicit_nets_ = next().text == "nettype_none";
    } else if (parse_unsupported_item() || parse_generate_item(items) || accept(";")) {
        return;
    } else if (at("input") || at("output") || at("inout") || at("wire") || at("reg") ||
               at("integer")) {
        parse_declaration(items);
    } else if (at("parameter") || at("localparam")) {
        bool is_local = next().text == "localparam";
        parse_parameters(items, is_local, false);
        expect(";");
    } else if (at("assign")) {
        parse_continuous_assign(items);
    } else if (at("always")) {
        parse_always(items);
    } else if (at("initial")) {
        item it;
        it.kind = item_kind::INITIAL;
        it.loc = here();
        next();
        it.body = parse_statement();
        declare_locals(items);
        items.push_back(it);
    } else if (peek().kind == token_kind::IDENTIFIER) {
        parse_instances(items);
    } else {
        error(std::format("unexpected '{}' in a module", peek().text));
        skip_statement();
    }
}

range parser::parse_range()
{
    range r;
    if (accept("[")) {
        r.msb = parse_expression();
        expect(":");
        r.lsb = parse_expression();
        expect("]");
    }
    return r;
}

// Direction, net kind, 'signed' and packed range: everything before the names.
decl parser::parse_declaration_prefix()
{
    decl d;
    if (accept("input")) {
        d.dir = direction::INPUT;
    } else if (accept("output")) {
        d.dir = direction::OUTPUT;
    } else if (accept("inout")) {
        d.dir = direction::INOUT;
    }
    if (accept("wire")) {
        d.kind = net_kind::WIRE;
    } else if (accept("reg")) {
        d.kind = net_kind::REG;
    } else if (accept("integer")) {
        d.kind = net_kind::INTEGER;
    }
    d.is_signed = accept("signed") || d.kind == net_kind::INTEGER;
    d.packed = parse_range();
    return d;
}

void parser::parse_declaration(std::vector<item> &items)
{
    decl prefix = parse_declaration_prefix();
    for (bool again = true; again; again = accept(",")) {
        item it;
        it.loc = here();
        auto *d = arena_.make<decl>(prefix);
        d->loc = it.loc;
        d->name = expect_name();
        d->unpacked = parse_range();
        if (at("[")) {
            error("memories with more than one dimension aren't supported yet");
        }
        d->init = accept("=") ? parse_expression() : nullptr;
        it.declaration = d;
        items.push_back(it);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

// In a module header, a ',' may be followed by the next 'parameter' rather than another name.
void parser::parse_parameters(std::vector<item> &items, bool is_local, bool in_header)
{
    parameter prefix;
    prefix.is_local = is_local;
    prefix.is_integer = accept("integer");
    prefix.is_signed = accept("signed") || prefix.is_integer;
    if (at("real") || at("time") || at("realtime")) {
        error(std::format("'{}' parameters aren't supported", peek().text));
        next();
    }
    prefix.packed = parse_range();
    while (true) {
        item it;
        it.kind = item_kind::PARAMETER;
        it.loc = here();
        auto *p = arena_.make<parameter>(prefix);
        p->loc = it.loc;
        p->name = expect_name();
        expect("=");
        p->value = parse_expression();
        it.param = p;
        items.push_back(it);
        if (!at(",") || (in_header && at("parameter", 1))) {
            return;
        }
        next();
    }
}

void parser::parse_continuous_assign(std::vector<item> &items)
{
    next();
    if (at("#") || at("(")) {
        error("delays and drive strengths on 'assign' aren't supported");
        skip_statement();
        return;
    }
    for (bool again = true; again; again = accept(",")) {
        item it;
        it.kind = item_kind::ASSIGN;
        it.loc = here();
        it.target = parse_lvalue();
        expect("=");
        it.value = parse_expression();
        items.push_back(it);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

void parser::parse_always(std::vector<item> &items)
{
    item it;
    it.kind = item_kind::ALWAYS;
    it.loc = here();
    next();
    if (!expect("@")) {
        error("an 'always' without '@' is testbench code, which isn't converted");
        parse_statement();
        return;
    }
    std::vector<event> events;
    if (accept("*")) {
        it.is_star = true;
    } else if (expect("(")) {
        if (accept("*")) {
            it.is_star = true;
        } else {
            for (bool again = true; again; again = accept("or") || accept(",")) {
                event e;
                if (accept("posedge")) {
                    e.edge = edge_kind::POSEDGE;
                } else if (accept("negedge")) {
                    e.edge = edge_kind::NEGEDGE;
                }
                e.signal = parse_expression();
                events.push_back(e);
            }
        }
        expect(")");
    }
    it.events = hb::common::make_array<event>(arena_, events);
    it.body = parse_statement();
    declare_locals(items);
    items.push_back(it);
}

// A named block's variables are static: declarations of the region, under names of their own.
void parser::declare_locals(std::vector<item> &items)
{
    for (decl *d : block_locals_) {
        item it;
        it.loc = d->loc;
        it.declaration = d;
        items.push_back(it);
    }
    block_locals_.clear();
}

std::span<connection> parser::parse_connections()
{
    std::vector<connection> list;
    while (!at(")") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        connection c;
        c.loc = here();
        if (accept(".")) {
            c.name = expect_name();
            expect("(");
            c.value = at(")") ? nullptr : parse_expression();
            expect(")");
        } else if (!at(",")) {
            c.value = parse_expression();
        }
        list.push_back(c);
        if (!accept(",") || pos_ == before) {
            break;
        }
    }
    expect(")");
    return hb::common::make_array<connection>(arena_, list);
}

void parser::parse_instances(std::vector<item> &items)
{
    std::string_view module_name = next().text;
    std::span<connection> parameters;
    if (accept("#")) {
        if (expect("(")) {
            parameters = parse_connections();
        }
    }
    for (bool again = true; again; again = accept(",")) {
        item it;
        it.kind = item_kind::INSTANCE;
        it.loc = here();
        auto *inst = arena_.make<instance>();
        inst->module_name = module_name;
        inst->parameters = parameters;
        inst->name = expect_name();
        if (at("[")) {
            error("arrays of instances aren't supported yet");
        }
        if (!expect("(")) {
            skip_statement();
            return;
        }
        inst->ports = parse_connections();
        it.inst = inst;
        items.push_back(it);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

} // namespace hb::verilog
