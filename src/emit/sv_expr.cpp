// sv_expr.cpp - SystemVerilog and Verilog text for expressions, types and declarations.
// SPDX-License-Identifier: Apache-2.0
#include "emit/sv_internal.hpp"

#include <algorithm>
#include <format>
#include <ranges>
#include <utility>

namespace hb::emit
{

namespace
{

} // namespace

// Puts a node's comments around the text emitted for it from 'start' on.
void attach(std::string &out, std::size_t start, const std::string &lead, const std::string &trail)
{
    if (!trail.empty()) {
        out.insert(std::min(out.find('\n', start), out.size()), trail);
    }
    out.insert(start, lead);
}

namespace
{

std::string emit_sv_only(emitter &ctx, const hb::ir::expr &e);
std::string emit_verilog_fill(emitter &ctx, const hb::ir::expr &e);

// Verilog parameters take their type from the value; 'integer' and '[0:0]' say it.
const char *generic_type_word(const emitter &ctx, const hb::ir::generic &g)
{
    if (g.is_string) {
        return ctx.verilog ? "" : "string ";
    }
    if (g.is_boolean) {
        return ctx.verilog ? "[0:0] " : "bit ";
    }
    return ctx.verilog ? "integer " : "int ";
}

} // namespace

// A module's '#( parameter int NAME = DEFAULT, ... )' list, between name and port list (SV ANSI).
// Empty without generics, so headers are unchanged for designs without them. A generic is a real
// SV 'parameter' (ir::generic), not a literal, so output stays parameterizable.
std::string emit_generic_header(emitter &ctx, std::span<const hb::ir::generic> generics)
{
    if (generics.empty()) {
        return "";
    }
    std::string out = " #(\n";
    for (std::size_t i = 0; i < generics.size(); ++i) {
        out += ctx.lead(generics[i].line, 1);
        if (generics[i].is_typed) {
            out += ctx.indent(1) + "parameter " +
                   emit_decl(ctx, generics[i].kind, generics[i].name, net_role::PARAM);
        } else {
            const char *sv_type = generic_type_word(ctx, generics[i]);
            out += ctx.indent(1) +
                   std::format("parameter {}{}", sv_type, ctx.resolve(generics[i].name));
        }
        if (generics[i].default_expr) {
            out += " = " + emit_expr(ctx, *generics[i].default_expr);
        } else if (!generics[i].default_value.empty()) {
            out += std::format(" = {}", generics[i].default_value);
        } else if (ctx.verilog) {
            // Verilog-2005 insists on a default; every instance must set the generic anyway.
            out += generics[i].is_string ? " = \"\"" : " = 0";
            out += " /* no default in the VHDL source */";
        }
        out += (i + 1 < generics.size()) ? "," : "";
        // A comment shared by one source line goes after its last item.
        if (i + 1 == generics.size() || generics[i + 1].line != generics[i].line) {
            out += ctx.trail(generics[i].line);
        }
        out += "\n";
    }
    out += ")";
    return out;
}

namespace
{

} // namespace

// Escapes `s` (already unescaped from VHDL's own doubled-quote rule) for
// an SV string literal: a backslash or a quote each need their own
// backslash there, same C-style escaping VHDL doesn't use at all.
std::string escape_string(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out;
}

namespace
{

} // namespace

// A 'string' local's or signal's pre-size initializer, e.g. ' = {8{" "}}'. SV's 'string' never
// auto-extends on an indexed write (unlike VHDL's declared length), so lower.cpp's
// resolve_string_length sets `t.width` to it. Empty when `t.width <= 0` (unconstrained).
std::string string_pre_size_initializer(const hb::ir::type &t)
{
    if (!t.is_string || t.width <= 0) {
        return "";
    }
    return " = {" + std::to_string(t.width) + "{\" \"}}";
}

namespace
{

std::string_view port_dir_text(hb::ir::port_dir dir)
{
    switch (dir) {
    case hb::ir::port_dir::INPUT:
        return "input";
    case hb::ir::port_dir::OUTPUT:
        return "output";
    case hb::ir::port_dir::INOUT:
        return "inout";
    }
    return "input"; // unreachable
}

} // namespace

std::string type_suffix(emitter &ctx, const hb::ir::type &t)
{
    if (t.width_hi_expr) {
        return std::format(" [{}:{}]", emit_expr(ctx, *t.width_hi_expr),
                           emit_expr(ctx, *t.width_lo_expr));
    }
    if (!t.width_expr.empty()) {
        return std::format(" [{}:{}]", t.width_expr, t.low);
    }
    if (t.width <= 1 && !t.is_vector) {
        return "";
    }
    return std::format(" [{}:{}]", t.low + t.width - 1, t.low);
}

namespace
{

} // namespace

// 'typedef enum logic [W-1:0] { LIT0, LIT1, ... } name;', one per module enum type, right after the
// module header. Signals name the type instead of a bare 'logic [..]' (enum-typed ports are
// rejected in lower.cpp's run()).
std::string emit_enum_typedef(emitter &ctx, const hb::ir::enum_type &e)
{
    std::string out = ctx.indent(1) + "typedef enum logic";
    if (e.width > 1) {
        out += std::format(" [{}:0]", e.width - 1);
    }
    out += " {";
    for (std::size_t i = 0; i < e.literals.size(); ++i) {
        out += ctx.resolve(e.literals[i]);
        out += e.values.empty() ? "" : std::format(" = {}", e.values[i]);
        out += (i + 1 < e.literals.size()) ? ", " : "";
    }
    out += std::format("}} {};\n", ctx.resolve(e.name));
    return out;
}

namespace
{

// An unpacked array dimension, e.g. ' [0:15]', which goes after the declared name. It keeps the
// VHDL range and direction, so an index means the same element on both sides.
std::string array_suffix(emitter &ctx, const hb::ir::type &t)
{
    if (t.array_depth <= 0) {
        return "";
    }
    auto bound = [&](const hb::ir::expr *symbolic, int value) {
        return symbolic ? emit_expr(ctx, *symbolic) : std::to_string(value);
    };
    return std::format(" [{}:{}]", bound(t.array_left_expr, t.array_left),
                       bound(t.array_right_expr, t.array_right));
}

} // namespace

// The type-and-name part of a declaration, e.g. 'logic [7:0] name', 'state_t name' or 'name
// [0:15]'. Shared by module signal declarations and record field declarations, which need identical
// type rendering.
std::string emit_decl(emitter &ctx, const hb::ir::type &t, std::string_view name, net_role role)
{
    std::string out;
    if (!t.enum_type_name.empty() || !t.record_type_name.empty()) {
        if (ctx.verilog) {
            ctx.fail("a named enumeration or record type reached the Verilog emitter");
        }
        out = ctx.resolve(t.enum_type_name.empty() ? t.record_type_name : t.enum_type_name);
    } else if (t.is_string && ctx.verilog) {
        ctx.fail("a VHDL string is not supported in Verilog output");
    } else if (t.is_string) {
        out = "string"; // SV's own dynamic string type; see ir::type::is_string
    } else if (t.is_char && !ctx.verilog) {
        out = "byte"; // SV's own 8-bit character type; see ir::type::is_char
    } else if (t.width == 0 && !t.width_hi_expr && t.width_expr.empty()) {
        bool four_state = ctx.verilog || (ctx.rewritten && role != net_role::PARAM);
        out = four_state ? "integer" : "int"; // a Verilog constant with no range
    } else {
        out = std::string(ctx.net_word(name, role));
        if (t.is_signed) {
            out += out.empty() ? "signed" : " signed";
        }
        std::string range = t.is_char ? " [7:0]" : type_suffix(ctx, t);
        out += out.empty() && !range.empty() ? range.substr(1) : range;
    }
    if (!name.empty()) {
        out += (out.empty() ? "" : " ") + ctx.resolve(name) + array_suffix(ctx, t);
    }
    return out;
}

// 'typedef struct packed { <field>; ... } name;', one per module record type, after the header.
// Fields are in *reverse* declaration order, matching GHDL's synthesis (first VHDL field at the
// LSBs, confirmed from its RTLIL). VHDL fixes no record bit layout; fields are accessed by name.

std::string emit_record_typedef(emitter &ctx, const hb::ir::record_type &r)
{
    std::string out = ctx.indent(1) + "typedef struct packed {\n";
    for (const hb::ir::record_field &field : std::views::reverse(r.fields)) {
        if (field.kind.array_depth > 0) {
            // A packed struct can't hold an unpacked array, so the field is a packed one.
            hb::ir::type element = field.kind;
            element.array_depth = 0;
            std::string range = type_suffix(ctx, element);
            std::string decl = emit_decl(ctx, element, field.name);
            std::string dims = array_suffix(ctx, field.kind);
            std::size_t at = range.empty() ? decl.rfind(' ') : decl.find(range);
            out += ctx.indent(2) + decl.substr(0, at) + dims + decl.substr(at) + ";\n";
            continue;
        }
        out += ctx.indent(2) + emit_decl(ctx, field.kind, field.name) + ";\n";
    }
    out += ctx.indent(1) + std::format("}} {};\n", ctx.resolve(r.name));
    return out;
}

namespace
{

} // namespace

std::string emit_port(emitter &ctx, const hb::ir::port &p)
{
    std::string direction = std::format("{:<6} ", port_dir_text(p.dir));
    std::string out = direction + emit_decl(ctx, p.kind, p.name);
    if (p.init && !ctx.verilog) { // Verilog-2005 sets it in an 'initial' block instead
        out += " = " + emit_expr(ctx, *p.init);
    }
    return out;
}

namespace
{

// Every binary/unary operator except concatenation (which uses SV's
// {a, b} syntax) and nand/nor (SV has no binary nand/nor operator, only
// unary reductions) maps directly to one SV operator.
std::string_view binary_op_text(hb::ir::binary_op op)
{
    switch (op) {
    case hb::ir::binary_op::ADD:
        return "+";
    case hb::ir::binary_op::SUB:
        return "-";
    case hb::ir::binary_op::MUL:
        return "*";
    case hb::ir::binary_op::DIV:
        return "/";
    case hb::ir::binary_op::REM:
        return "%";
    case hb::ir::binary_op::SHL:
        return "<<";
    case hb::ir::binary_op::SHR:
        return ">>>";
    case hb::ir::binary_op::CONCAT:
        return ""; // emitted specially, see emit_expr
    case hb::ir::binary_op::EQ:
        return "==";
    case hb::ir::binary_op::NEQ:
        return "!=";
    case hb::ir::binary_op::LT:
        return "<";
    case hb::ir::binary_op::LTE:
        return "<=";
    case hb::ir::binary_op::GT:
        return ">";
    case hb::ir::binary_op::GTE:
        return ">=";
    case hb::ir::binary_op::SHR_ZERO:
        return ">>";
    case hb::ir::binary_op::LOGICAL_AND:
        return "&";
    case hb::ir::binary_op::LOGICAL_OR:
        return "|";
    case hb::ir::binary_op::LOGICAL_XOR:
        return "^";
    case hb::ir::binary_op::LOGICAL_NAND:
    case hb::ir::binary_op::LOGICAL_NOR:
        return ""; // both emitted specially, see emit_binary_bare
    case hb::ir::binary_op::LOGICAL_XNOR:
        return "^~";
    case hb::ir::binary_op::POW:
        return "**";
    }
    return ""; // unreachable
}

} // namespace

// Adds one item of a comma-separated list, breaking long lists into lines: a memory image on
// one line is more than Verilator reads (40,000 tokens).
void append_item(std::string &list, const std::string &item)
{
    if (!list.empty()) {
        std::size_t line = list.size() - (list.rfind('\n') + 1); // npos + 1 is 0
        list += line + item.size() > 100 ? ",\n        " : ", ";
    }
    list += item;
}

namespace
{

// '(others => b)' where Verilog has no unsized fill: lowering gave the width, else only 0, x and z
// have a literal that adapts to the context.
std::string emit_verilog_fill(emitter &ctx, const hb::ir::expr &e)
{
    std::string_view bit = e.a->text;
    std::string count = e.width > 0 ? std::to_string(e.width) : "";
    if (count.empty() && e.b) {
        count = emit_expr(ctx, *e.b);
    }
    if (!count.empty()) {
        return std::format("{{{}{{1'b{}}}}}", count, bit);
    }
    if (bit != "1") {
        return std::format("'b{}", bit);
    }
    ctx.fail("a fill with ones needs a known width in Verilog output");
    return "";
}

// The operands of a concatenation, those of a nested one included: '{a, {b, c}}' is '{a, b, c}'.
void append_concat_items(emitter &ctx, const hb::ir::expr &e, std::string &out)
{
    for (const hb::ir::expr *operand : {e.a, e.b}) {
        if (operand->kind == hb::ir::expr_kind::BINARY &&
            operand->bop == hb::ir::binary_op::CONCAT) {
            append_concat_items(ctx, *operand, out);
            continue;
        }
        out += (out.empty() ? "" : ", ") + emit_expr(ctx, *operand);
    }
}

// The operator form with no enclosing parens, e.g. "a == b" or "{a, b}". emit_expr() adds a "(...)"
// pair when nested in another expression; emit_condition() uses the bare form, since 'if (...)'
// already supplies the parens.
std::string emit_binary_bare(emitter &ctx, const hb::ir::expr &e)
{
    if (e.bop == hb::ir::binary_op::CONCAT) {
        std::string items;
        append_concat_items(ctx, e, items);
        return "{" + items + "}";
    }
    if (e.bop == hb::ir::binary_op::LOGICAL_NAND) {
        return std::format("~({} & {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    }
    if (e.bop == hb::ir::binary_op::LOGICAL_NOR) {
        return std::format("~({} | {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    }
    return std::format("{} {} {}", emit_expr(ctx, *e.a), binary_op_text(e.bop),
                       emit_expr(ctx, *e.b));
}

} // namespace

std::string emit_expr(emitter &ctx, const hb::ir::expr &e)
{
    switch (e.kind) {
    case hb::ir::expr_kind::NAME:
        return ctx.ref(e.text);
    case hb::ir::expr_kind::BIT_CONST:
        return std::format("1'b{}", e.text);
    case hb::ir::expr_kind::INT_CONST:
        return std::string(e.text);
    case hb::ir::expr_kind::BIT_VECTOR_CONST:
        // At a width only elaboration knows, a signed literal must say so to extend by sign.
        return std::format("{}'{}b{}", e.text.size(), e.is_signed && e.width_expr ? "s" : "",
                           e.text);
    case hb::ir::expr_kind::STRING_CONST:
        return std::format("\"{}\"", escape_string(e.text));
    case hb::ir::expr_kind::FILL:
        // e.a is guaranteed to be bit_const by IR lowering; SV's unsized
        // fill literal ('0, '1, 'x, 'z) replicates it to the target's
        // width.
        return ctx.verilog || ctx.rewritten ? emit_verilog_fill(ctx, e)
                                            : std::format("'{}", e.a->text);
    case hb::ir::expr_kind::UNARY:
        switch (e.uop) {
        case hb::ir::unary_op::LOGICAL_NOT:
            return std::format("(~{})", emit_expr(ctx, *e.a));
        case hb::ir::unary_op::NEGATE:
            return std::format("(-{})", emit_expr(ctx, *e.a));
        case hb::ir::unary_op::REDUCE_AND:
            return std::format("(&{})", emit_expr(ctx, *e.a));
        case hb::ir::unary_op::REDUCE_OR:
            return std::format("(|{})", emit_expr(ctx, *e.a));
        case hb::ir::unary_op::REDUCE_XOR:
            return std::format("(^{})", emit_expr(ctx, *e.a));
        }
        return ""; // unreachable
    case hb::ir::expr_kind::BINARY:
        return e.bop == hb::ir::binary_op::CONCAT ? emit_binary_bare(ctx, e)
                                                  : "(" + emit_binary_bare(ctx, e) + ")";
    case hb::ir::expr_kind::SIZE_CAST:
    case hb::ir::expr_kind::RESIZE:
    case hb::ir::expr_kind::PATTERN:
    case hb::ir::expr_kind::RECORD_CONSTRUCT:
    case hb::ir::expr_kind::FIELD:
        if (ctx.verilog) {
            ctx.fail("an expression only SystemVerilog has reached the Verilog emitter");
            return "";
        }
        return emit_sv_only(ctx, e);
    case hb::ir::expr_kind::SIGNED_CAST:
        return std::format("$signed({})", emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::REPLICATE:
        return std::format("{{{}{{{}}}}}",
                           e.b ? emit_expr(ctx, *e.b) : std::to_string(e.replicate_count),
                           emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::SLICE:
        if (e.indexed_width > 0 || e.indexed_width_expr) {
            std::string width = e.indexed_width_expr ? emit_expr(ctx, *e.indexed_width_expr)
                                                     : std::to_string(e.indexed_width);
            return std::format("{}[{} +: {}]", emit_expr(ctx, *e.a),
                               emit_expr(ctx, *e.slice_lo_expr), width);
        }
        if (e.slice_hi_expr) {
            return std::format("{}[{}:{}]", emit_expr(ctx, *e.a), emit_expr(ctx, *e.slice_hi_expr),
                               emit_expr(ctx, *e.slice_lo_expr));
        }
        return e.slice_hi == e.slice_lo
                   ? std::format("{}[{}]", emit_expr(ctx, *e.a), e.slice_hi)
                   : std::format("{}[{}:{}]", emit_expr(ctx, *e.a), e.slice_hi, e.slice_lo);
    case hb::ir::expr_kind::COND:
        return std::format("({} ? {} : {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b),
                           emit_expr(ctx, *e.c));
    case hb::ir::expr_kind::INDEX:
        return std::format("{}[{}]", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    case hb::ir::expr_kind::CALL: {
        // 'name'(..)', a cast to an enum: the '?:' it takes brings its own parentheses.
        if (e.text.ends_with('\'')) {
            return std::string(e.text) + emit_expr(ctx, *e.args[0]);
        }
        if (e.text == "$at_least_one") { // the Verilog front end's own guard
            std::string value = emit_expr(ctx, *e.args[0]);
            return std::format("(({0}) > 0 ? ({0}) : 1)", value);
        }
        std::string args;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            args += emit_expr(ctx, *e.args[i]);
            args += (i + 1 < e.args.size()) ? ", " : "";
        }
        return std::format("{}({})", ctx.ref(e.text), args);
    }
    }
    return ""; // unreachable
}

namespace
{

// The expressions only SystemVerilog has: casts, array and record literals, record fields.
std::string emit_sv_only(emitter &ctx, const hb::ir::expr &e)
{
    switch (e.kind) {
    case hb::ir::expr_kind::SIZE_CAST: {
        bool plain =
            e.text == "int" ||
            (!e.text.empty() && e.text.find_first_not_of("0123456789") == std::string_view::npos);
        std::string width = plain ? std::string(e.text) : "(" + std::string(e.text) + ")";
        if (e.b) {
            width = "(" + emit_expr(ctx, *e.b) + ")";
        }
        return std::format("{}'({})", width, emit_expr(ctx, *e.a));
    }
    case hb::ir::expr_kind::RESIZE:
        return std::format("{}'({})", e.width, emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::FIELD:
        return std::format("{}.{}", emit_expr(ctx, *e.a), ctx.resolve(e.text));
    case hb::ir::expr_kind::PATTERN: {
        std::string items;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            std::string key;
            if (!e.keys.empty()) {
                key = (e.keys[i] ? emit_expr(ctx, *e.keys[i]) : std::string("default")) + ": ";
            }
            append_item(items, key + emit_expr(ctx, *e.args[i]));
        }
        return "'{" + items + "}";
    }
    case hb::ir::expr_kind::RECORD_CONSTRUCT: {
        std::string fields;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            fields += std::format("{}: {}", e.field_names[i], emit_expr(ctx, *e.args[i]));
            fields += (i + 1 < e.args.size()) ? ", " : "";
        }
        return std::format("'{{{}}}", fields);
    }
    default:
        return "";
    }
}

} // namespace

// For a top-level 'if'/'elsif' condition: 'if (...)' already supplies
// the enclosing parens, so a binary condition doesn't need its own.
std::string emit_condition(emitter &ctx, const hb::ir::expr &e)
{
    if (e.kind == hb::ir::expr_kind::BINARY && e.bop != hb::ir::binary_op::CONCAT) {
        return emit_binary_bare(ctx, e);
    }
    return emit_expr(ctx, e);
}

namespace
{

} // namespace

} // namespace hb::emit
