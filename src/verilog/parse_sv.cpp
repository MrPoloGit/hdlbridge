// parse_sv.cpp - what SystemVerilog adds: packages, types, declarations, patterns and 'inside'.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/parser.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace hb::verilog
{

namespace
{

constexpr int max_type_nesting = 100;

struct atom_type {
    std::string_view word;
    int width;
    bool is_signed;
};

constexpr std::array<atom_type, 5> atoms = {{
    {"integer", 32, true},
    {"int", 32, true},
    {"shortint", 16, true},
    {"longint", 64, true},
    {"byte", 8, true},
}};

// The words a name followed by another word is not a type.
constexpr std::array<std::string_view, 34> statement_words = {
    "assign", "always", "always_comb", "always_ff", "always_latch", "initial", "begin",
    "end",    "if",     "else",        "case",      "casez",        "casex",   "for",
    "while",  "repeat", "return",      "unique",    "priority",     "unique0", "generate",
    "genvar", "module", "endmodule",   "function",  "task",         "assert",  "assume",
    "cover",  "import", "typedef",     "parameter", "localparam",   "final"};

// IEEE 1800-2017 table B.1, sorted.
// clang-format off
constexpr std::array<std::string_view, 248> reserved_words = {
    "accept_on", "alias", "always", "always_comb", "always_ff", "always_latch", "and", "assert",
    "assign", "assume", "automatic", "before", "begin", "bind", "bins", "binsof", "bit", "break",
    "buf", "bufif0", "bufif1", "byte", "case", "casex", "casez", "cell", "chandle", "checker",
    "class", "clocking", "cmos", "config", "const", "constraint", "context", "continue", "cover",
    "covergroup", "coverpoint", "cross", "deassign", "default", "defparam", "design", "disable",
    "dist", "do", "edge", "else", "end", "endcase", "endchecker", "endclass", "endclocking",
    "endconfig", "endfunction", "endgenerate", "endgroup", "endinterface", "endmodule",
    "endpackage", "endprimitive", "endprogram", "endproperty", "endsequence", "endspecify",
    "endtable", "endtask", "enum", "event", "eventually", "expect", "export", "extends", "extern",
    "final", "first_match", "for", "force", "foreach", "forever", "fork", "forkjoin", "function",
    "generate", "genvar", "global", "highz0", "highz1", "if", "iff", "ifnone", "ignore_bins",
    "illegal_bins", "implements", "implies", "import", "incdir", "include", "initial", "inout",
    "input", "inside", "instance", "int", "integer", "interconnect", "interface", "intersect",
    "join", "join_any", "join_none", "large", "let", "liblist", "library", "local", "localparam",
    "logic", "longint", "macromodule", "matches", "medium", "modport", "module", "nand", "negedge",
    "nettype", "new", "nexttime", "nmos", "nor", "noshowcancelled", "not", "notif0", "notif1",
    "null", "or", "output", "package", "packed", "parameter", "pmos", "posedge", "primitive",
    "priority", "program", "property", "protected", "pull0", "pull1", "pulldown", "pullup",
    "pulsestyle_ondetect", "pulsestyle_onevent", "pure", "rand", "randc", "randcase",
    "randsequence", "rcmos", "real", "realtime", "ref", "reg", "reject_on", "release", "repeat",
    "restrict", "return", "rnmos", "rpmos", "rtran", "rtranif0", "rtranif1", "s_always",
    "s_eventually", "s_nexttime", "s_until", "s_until_with", "scalared", "sequence", "shortint",
    "shortreal", "showcancelled", "signed", "small", "soft", "solve", "specify", "specparam",
    "static", "string", "strong", "strong0", "strong1", "struct", "super", "supply0", "supply1",
    "sync_accept_on", "sync_reject_on", "table", "tagged", "task", "this", "throughout", "time",
    "timeprecision", "timeunit", "tran", "tranif0", "tranif1", "tri", "tri0", "tri1", "triand",
    "trior", "trireg", "type", "typedef", "union", "unique", "unique0", "unsigned", "until",
    "until_with", "untyped", "use", "uwire", "var", "vectored", "virtual", "void", "wait",
    "wait_order", "wand", "weak", "weak0", "weak1", "while", "wildcard", "wire", "with", "within",
    "wor", "xnor", "xor"};
// clang-format on

bool is_statement_word(std::string_view text)
{
    return std::ranges::find(statement_words, text) != statement_words.end();
}

} // namespace

void parser::check_name(const token &t)
{
    // After another error the parser may be lost, and would call any keyword a name.
    if (t.is_sv && !t.is_escaped && diagnostics_.error_count() == refused_names_ &&
        std::ranges::binary_search(reserved_words, t.text)) {
        ++refused_names_;
        diagnostics_.report(
            hb::common::severity::ERROR, {std::string(t.file), t.line, t.column},
            std::format("'{}' is a reserved word in SystemVerilog, so it can't be a name", t.text));
    }
}

package_decl *parser::parse_package()
{
    auto *p = arena_.make<package_decl>();
    p->loc = here();
    next();
    accept("automatic");
    p->name = expect_name();
    expect(";");
    std::vector<item> items;
    while (!at("endpackage") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        if (at("parameter") || at("localparam")) {
            next();
            parse_parameters(items, true, false);
            expect(";");
        } else if (at("typedef")) {
            parse_typedef(items);
        } else if (at("import")) {
            parse_import(items);
        } else if (at("function")) {
            parse_routine(items);
        } else if (!accept(";")) {
            error(std::format("'{}' isn't supported in a package yet", peek().text));
            skip_statement();
        }
        if (pos_ == before) {
            next();
        }
    }
    expect("endpackage");
    accept_label();
    p->items = hb::common::make_array<item>(arena_, items);
    return p;
}

// 'import a::*, b::name;'
void parser::parse_import(std::vector<item> &items)
{
    next();
    for (bool again = true; again; again = accept(",")) {
        item it;
        it.kind = item_kind::IMPORT;
        it.loc = here();
        it.name = expect_name();
        expect("::");
        it.member = accept("*") ? std::string_view("*") : expect_name();
        items.push_back(it);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

void parser::parse_typedef(std::vector<item> &items)
{
    item it;
    it.kind = item_kind::TYPEDEF;
    it.loc = here();
    next();
    it.type = parse_type();
    it.name = expect_name();
    if (at("[")) {
        error("a typedef of an unpacked array isn't supported yet");
        parse_dimension();
    }
    if (!expect(";")) {
        skip_statement();
        return;
    }
    items.push_back(it);
}

// The items only SystemVerilog has. False if this is not one of them.
bool parser::parse_sv_item(std::vector<item> &items)
{
    if (at("typedef")) {
        parse_typedef(items);
    } else if (at("import")) {
        parse_import(items);
    } else if (at("always_comb") || at("always_ff") || at("always_latch")) {
        parse_always(items);
    } else if (at("assert") || at("assume") || at("cover") || at("final")) {
        skip_assertion();
    } else if (at_data_type()) {
        parse_sv_declaration(items);
    } else {
        return false;
    }
    return true;
}

bool parser::at_data_type() const
{
    for (std::string_view word : {"input", "output", "inout", "wire", "reg", "logic", "bit", "var",
                                  "struct", "enum", "signed"}) {
        if (at(word)) {
            return true;
        }
    }
    bool is_atom = std::ranges::any_of(atoms, [&](const atom_type &a) { return at(a.word); });
    return is_atom || at_named_type();
}

// 'name x', 'pkg::name x' or 'name [3:0] x', where an instance would have '(' after the second.
bool parser::at_named_type(bool can_be_instance) const
{
    const token &first = peek();
    if (first.kind != token_kind::IDENTIFIER || is_statement_word(first.text)) {
        return false;
    }
    std::size_t i = at("::", 1) ? 3 : 1;
    while (at("[", i)) {
        int depth = 0;
        for (bool is_open = true; is_open; is_open = depth > 0 && peek(i).kind != token_kind::END) {
            depth += at("[", i) ? 1 : 0;
            depth -= at("]", i) ? 1 : 0;
            ++i;
        }
    }
    const token &second = peek(i);
    return second.kind == token_kind::IDENTIFIER && !is_statement_word(second.text) &&
           !(can_be_instance && at("(", i + 1));
}

// The type before the names of a declaration; nothing written is a one-bit 'logic'.
type_ref *parser::parse_type(bool can_be_instance)
{
    auto *t = arena_.make<type_ref>();
    t->loc = here();
    if (depth_ >= max_type_nesting) { // a struct in a struct in a struct ..
        error("types are nested too deeply");
        skip_statement();
        return t;
    }
    ++depth_;
    // NOLINTNEXTLINE(*-qualified-auto): a class in MSVC, a pointer elsewhere
    const auto atom = std::ranges::find_if(atoms, [&](const atom_type &a) { return at(a.word); });
    if (at("struct") || at("union")) {
        parse_struct(*t);
    } else if (at("enum")) {
        parse_enum(*t);
    } else if (atom != atoms.end()) {
        next();
        t->kind = type_kind::ATOM;
        t->atom_width = atom->width;
        t->is_signed = atom->is_signed;
    } else if (accept("logic") || accept("bit") || accept("reg") || accept("wire")) {
        t->kind = type_kind::BITS;
    } else if (at_named_type(can_be_instance)) {
        t->kind = type_kind::NAMED;
        t->name = next().text;
        if (accept("::")) {
            t->package = t->name;
            t->name = expect_name();
        }
    }
    if (accept("signed")) {
        t->is_signed = true;
    } else if (accept("unsigned")) {
        t->is_signed = false;
    }
    std::vector<range> dims;
    while (at("[")) {
        dims.push_back(parse_dimension());
    }
    t->dims = hb::common::make_array<range>(arena_, dims);
    --depth_;
    return t;
}

// 'struct packed { <type> a, b; ... }'
void parser::parse_struct(type_ref &type)
{
    type.kind = type_kind::STRUCT;
    if (at("union")) {
        error("unions aren't supported yet");
    }
    next();
    if (!accept("packed")) {
        error("only packed structs are supported");
    }
    type.is_signed = accept("signed");
    if (!expect("{")) {
        return;
    }
    std::vector<struct_field> fields;
    while (!at("}") && peek().kind != token_kind::END) {
        std::size_t before = pos_;
        type_ref *member = parse_type();
        for (bool again = true; again; again = accept(",")) {
            struct_field f;
            f.loc = here();
            f.name = expect_name();
            f.type = member;
            fields.push_back(f);
        }
        if (!expect(";")) {
            skip_statement();
        }
        if (pos_ == before) {
            next();
        }
    }
    expect("}");
    type.fields = hb::common::make_array<struct_field>(arena_, fields);
}

// 'enum logic [1:0] { A, B = 2'b10 }'
void parser::parse_enum(type_ref &type)
{
    type.kind = type_kind::ENUM;
    next();
    bool is_word = at("logic") || at("bit") || at("reg") || at("int") || at("integer") ||
                   at("byte") || at("shortint") || at("longint");
    if (!at("{") && !is_word && peek().kind == token_kind::IDENTIFIER) {
        // 'enum some_t {..}': a typedef's name is the base, with nothing declared after it.
        type.base = arena_.make<type_ref>();
        type.base->kind = type_kind::NAMED;
        type.base->loc = here();
        type.base->name = next().text;
        if (accept("::")) {
            type.base->package = type.base->name;
            type.base->name = expect_name();
        }
    } else if (!at("{")) {
        type.base = parse_type();
    }
    if (!expect("{")) {
        return;
    }
    std::vector<enum_member> members;
    for (bool again = true; again && !at("}"); again = accept(",")) {
        enum_member m;
        m.loc = here();
        m.name = expect_name();
        if (at("[")) {
            error("ranges of enumeration names aren't supported yet");
            parse_dimension();
        }
        m.value = accept("=") ? parse_expression() : nullptr;
        members.push_back(m);
    }
    expect("}");
    type.members = hb::common::make_array<enum_member>(arena_, members);
}

expr *parser::make_number(long long value, location loc)
{
    expr *e = make(expr_kind::NUMBER, loc);
    std::string bits;
    for (int i = 31; i >= 0; --i) {
        bits += ((value >> i) & 1) != 0 ? '1' : '0';
    }
    char *copy = arena_.allocate_bytes(bits.size(), 1);
    std::copy(bits.begin(), bits.end(), copy);
    e->bits = {copy, bits.size()};
    e->is_signed = true;
    return e;
}

// '[msb:lsb]', or SystemVerilog's '[size]', which is '[0:size-1]'.
range parser::parse_dimension()
{
    range r;
    location loc = here();
    if (!expect("[")) {
        return r;
    }
    r.msb = parse_expression();
    if (accept(":")) {
        r.lsb = parse_expression();
    } else {
        r.lsb = make(expr_kind::BINARY, loc, "-", r.msb, make_number(1, loc));
        r.msb = make_number(0, loc);
    }
    expect("]");
    return r;
}

// Direction, net or variable kind and type: everything before the names.
decl parser::parse_sv_prefix()
{
    decl d;
    if (accept("input")) {
        d.dir = direction::INPUT;
    } else if (accept("output")) {
        d.dir = direction::OUTPUT;
    } else if (accept("inout")) {
        d.dir = direction::INOUT;
    }
    bool is_net = at("wire");
    bool is_variable = accept("var");
    if (is_net && (at("logic", 1) || at("reg", 1))) {
        next(); // 'wire logic'
    }
    is_variable = is_variable || at("reg") || at("bit") || at("int") || at("integer") ||
                  at("byte") || at("shortint") || at("longint");
    bool is_logic = at("logic") || at("struct") || at("enum") || at_named_type();
    d.type = parse_type();
    if (is_net) {
        d.kind = net_kind::WIRE;
    } else if (is_variable || (is_logic && d.dir == direction::NONE)) {
        d.kind = net_kind::REG;
    }
    return d;
}

// A module's or a generate block's signals. 'logic' there may be driven either way: what drives
// it decides, so it is left as NONE until the lowering sees.
void parser::parse_sv_declaration(std::vector<item> &items)
{
    decl prefix = parse_sv_prefix();
    for (bool again = true; again; again = accept(",")) {
        item it;
        it.loc = here();
        auto *d = arena_.make<decl>(prefix);
        d->loc = it.loc;
        d->name = expect_name();
        if (at("[")) {
            d->unpacked = parse_dimension();
        }
        if (at("[")) {
            error("memories with more than one dimension aren't supported yet");
            parse_dimension();
        }
        d->init = accept("=") ? parse_expression() : nullptr;
        it.declaration = d;
        items.push_back(it);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

// A variable declared in a block, maybe with the value it takes each time the block is entered.
void parser::parse_sv_locals(std::vector<decl *> &locals, std::vector<stmt *> *starts)
{
    accept("automatic");
    decl prefix = parse_sv_prefix();
    prefix.kind = net_kind::REG;
    for (bool again = true; again; again = accept(",")) {
        auto *d = arena_.make<decl>(prefix);
        d->loc = here();
        d->name = expect_name();
        if (at("[")) {
            d->unpacked = parse_dimension();
        }
        for (const decl *other : locals) {
            if (other->name == d->name) {
                error(std::format("'{}' is declared more than once", d->name));
            }
        }
        if (at("=") && !starts) {
            error("a variable declared in a block can't have a starting value yet");
            skip_statement();
            return;
        }
        if (accept("=")) { // in a function it is set at each call
            auto *start = arena_.make<stmt>();
            start->kind = stmt_kind::ASSIGN;
            start->loc = d->loc;
            start->is_blocking = true;
            start->target = make(expr_kind::NAME, d->loc, d->name);
            start->value = parse_expression();
            starts->push_back(start);
        }
        locals.push_back(d);
    }
    if (!expect(";")) {
        skip_statement();
    }
}

// Assertions don't describe hardware: docs/PLAN.md section 3 drops them going to Verilog.
void parser::skip_assertion()
{
    const token &t = peek();
    diagnostics_.report(hb::common::severity::WARNING, {std::string(t.file), t.line, t.column},
                        std::format("'{}' is left out of the output", t.text), "ASSERT");
    bool is_final = at("final");
    next();
    accept("final");
    accept("property");
    if (is_final) {
        parse_statement();
        return;
    }
    if (accept("(")) {
        int depth = 1;
        while (depth > 0 && peek().kind != token_kind::END) {
            depth += at("(") ? 1 : 0;
            depth -= at(")") ? 1 : 0;
            next();
        }
    }
    if (!at("else")) {
        parse_statement(); // the pass action, or just ';'
    }
    if (accept("else")) {
        parse_statement();
    }
}

// ''{a, b}', ''{field: a, default: '0}' or ''{4{a}}'.
expr *parser::parse_pattern()
{
    location loc = here();
    next();
    next();
    std::vector<expr *> values;
    std::vector<expr *> keys;
    for (bool again = true; again && !at("}"); again = accept(",")) {
        expr *first = nullptr;
        expr *key = nullptr;
        if (at("default") && at(":", 1)) {
            key = make(expr_kind::NAME, here(), next().text);
            next();
            first = parse_expression();
        } else {
            first = parse_expression();
            if (accept(":")) {
                key = first;
                first = parse_expression();
            }
        }
        if (at("{") && !key && values.empty()) { // ''{count{a, b}}'
            next();
            std::vector<expr *> repeated;
            for (bool more = true; more; more = accept(",")) {
                repeated.push_back(parse_expression());
            }
            expect("}");
            expr *result = make(expr_kind::PATTERN, loc, {}, first);
            result->args = hb::common::make_array<expr *>(arena_, repeated);
            expect("}");
            return result;
        }
        values.push_back(first);
        keys.push_back(key);
    }
    expect("}");
    expr *result = make(expr_kind::PATTERN, loc);
    result->args = hb::common::make_array<expr *>(arena_, values);
    result->keys = hb::common::make_array<expr *>(arena_, keys);
    return result;
}

// 'value inside { a, [b:c] }'
expr *parser::parse_inside(expr *value)
{
    location loc = here();
    next();
    std::vector<expr *> items;
    if (expect("{")) {
        for (bool again = true; again && !at("}"); again = accept(",")) {
            location at_item = here();
            if (accept("[")) {
                expr *low = parse_expression();
                expect(":");
                expr *high = parse_expression();
                expect("]");
                items.push_back(make(expr_kind::RANGE, at_item, {}, low, high));
            } else {
                items.push_back(parse_expression());
            }
        }
        expect("}");
    }
    expr *e = make(expr_kind::INSIDE, loc, {}, value);
    e->args = hb::common::make_array<expr *>(arena_, items);
    return e;
}

// 'i++', 'i--' and 'x += e' as the assignments they mean. Null if `target` isn't followed by one.
stmt *parser::parse_update(expr *target, location loc)
{
    constexpr std::array<std::string_view, 12> updates = {
        "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>="};
    // NOLINTNEXTLINE(*-qualified-auto): a class in MSVC, a pointer elsewhere
    const auto found = std::ranges::find_if(updates, [&](std::string_view u) { return at(u); });
    if (!is_sv() || found == updates.end()) {
        return nullptr;
    }
    location where = here();
    std::string_view word = next().text;
    bool is_step = word == "++" || word == "--";
    std::string_view op = is_step ? word.substr(0, 1) : word.substr(0, word.size() - 1);
    expr *amount = is_step ? make_number(1, where) : parse_expression();
    return make_update(target, loc, op, where, amount);
}

// '++i' and '--i' as a statement or a loop's step, where they mean what 'i++' does.
stmt *parser::parse_prefix_step()
{
    if (!is_sv() || !(at("++") || at("--"))) {
        return nullptr;
    }
    location where = here();
    std::string_view op = next().text.substr(0, 1);
    expr *target = parse_lvalue();
    return make_update(target, where, op, where, make_number(1, where));
}

// 'target = target op amount'.
stmt *parser::make_update(expr *target, location loc, std::string_view op, location where,
                          expr *amount)
{
    auto *s = arena_.make<stmt>();
    s->kind = stmt_kind::ASSIGN;
    s->loc = loc;
    s->is_blocking = true;
    s->target = target;
    // The target is read again: a copy, since renaming a local rewrites names in place.
    auto *read = arena_.make<expr>(*target);
    s->value = make(expr_kind::BINARY, where, op, read, amount);
    return s;
}

// 'unique case', 'return', and the statements a block's declarations can be. Null otherwise.
stmt *parser::parse_sv_statement()
{
    location loc = here();
    if (at("unique") || at("priority") || at("unique0")) {
        next();
        bool is_case = at("case") || at("casez") || at("casex");
        stmt *s = parse_statement();
        s->is_unique = is_case;
        return s;
    }
    if (accept("return")) {
        auto *s = arena_.make<stmt>();
        s->kind = stmt_kind::RETURN;
        s->loc = loc;
        s->value = at(";") ? nullptr : parse_expression();
        expect(";");
        return s;
    }
    if (at("assert") || at("assume") || at("cover")) {
        skip_assertion();
        auto *s = arena_.make<stmt>();
        s->loc = loc;
        return s;
    }
    return nullptr;
}

} // namespace hb::verilog
