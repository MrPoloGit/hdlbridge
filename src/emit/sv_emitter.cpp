// sv_emitter.cpp - renders an IR module as SystemVerilog text.
// SPDX-License-Identifier: Apache-2.0
#include "emit/sv_emitter.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "common/case.hpp"

namespace hb::emit
{

namespace
{

// A practical subset of SystemVerilog/Verilog keywords that VHDL signal, port or variable names are
// likely to collide with. Not the full grammar; extend it when a real design hits a gap
// (docs/PLAN.md section 7).
bool is_reserved_word(std::string_view name)
{
    static const std::unordered_set<std::string_view> keywords = {
        "module",       "endmodule",   "input",      "output",       "inout",        "logic",
        "wire",         "reg",         "tri",        "always",       "always_ff",    "always_comb",
        "always_latch", "initial",     "final",      "begin",        "end",          "if",
        "else",         "case",        "casex",      "casez",        "endcase",      "default",
        "for",          "while",       "do",         "repeat",       "forever",      "break",
        "continue",     "return",      "function",   "endfunction",  "task",         "endtask",
        "automatic",    "static",      "const",      "var",          "parameter",    "localparam",
        "specparam",    "genvar",      "generate",   "endgenerate",  "assign",       "deassign",
        "posedge",      "negedge",     "edge",       "package",      "endpackage",   "import",
        "export",       "program",     "endprogram", "interface",    "endinterface", "modport",
        "class",        "endclass",    "extends",    "virtual",      "struct",       "union",
        "packed",       "enum",        "typedef",    "type",         "signed",       "unsigned",
        "bit",          "byte",        "shortint",   "int",          "longint",      "integer",
        "real",         "realtime",    "shortreal",  "time",         "void",         "string",
        "event",        "chandle",     "primitive",  "endprimitive", "table",        "endtable",
        "fork",         "join",        "join_any",   "join_none",    "disable",      "wait",
        "force",        "release",     "rand",       "randc",        "constraint",   "randomize",
        "property",     "endproperty", "sequence",   "endsequence",  "assert",       "assume",
        "cover",        "bind",        "defparam",   "unique",       "priority",     "new",
        "null",         "this",        "super",      "local",        "extern",       "pure",
        "context",      "alias",       "let",        "and",          "or",           "not",
        "nand",         "nor",         "xor",        "xnor",         "buf",          "inside",
        "with",         "soft",        "dist",
    };
    return keywords.contains(name);
}

// A comment opening with a tool's name would be read as an instruction to it.
std::string comment_text(std::string_view text)
{
    std::string_view rest = text.substr(std::min(text.find_first_not_of(" \t"), text.size()));
    std::string start;
    for (char c : rest.substr(0, 12)) {
        start += hb::common::to_lower(c);
    }
    for (std::string_view tool :
         {"verilator", "synopsys", "synthesis", "pragma", "cadence", "ambit", "exemplar",
          "synplicity", "yosys", "altera", "xilinx", "verilint", "coverage"}) {
        if (start.starts_with(tool)) {
            return "// (vhdl) " + std::string(rest);
        }
    }
    return "//" + std::string(text);
}

// Per-module emitter state: tracks every identifier this module has had
// to rename so far (so a name is escaped the same way everywhere it is
// used, and only once), and where to record it for `--name-map`.
struct emitter {
    std::unordered_map<std::string_view, std::string> renamed;
    std::unordered_map<std::string, std::string_view> declared; // lowercase -> as declared
    std::vector<name_mapping> *name_map = nullptr;
    style_options style;
    int width_checks = 0; // numbers their generate blocks
    const hb::common::comment_table *comments = nullptr;
    std::unordered_set<int> led, trailed; // source lines whose comments are already out

    // Returns `name`, escaped (IEEE 1800 escaped identifier syntax,
    // `\name ` with the trailing space the delimiter) if it collides
    // with a SystemVerilog keyword, otherwise unchanged.
    std::string resolve(std::string_view name)
    {
        auto it = renamed.find(name);
        if (it != renamed.end()) {
            return it->second;
        }
        if (!is_reserved_word(name)) {
            return std::string(name);
        }
        std::string escaped = std::format("\\{} ", name);
        renamed.emplace(name, escaped);
        if (name_map) {
            name_map->push_back({std::string(name), escaped});
        }
        return escaped;
    }

    void declare(std::string_view name) { declared[hb::common::to_lower(name)] = name; }

    // A reference to a signal-like object, spelled as declared: SV is case-sensitive, VHDL isn't.
    std::string ref(std::string_view name)
    {
        auto it = declared.find(hb::common::to_lower(name));
        return resolve(it != declared.end() ? it->second : name);
    }

    // One indent level of text ('--style indent'/'indent-char', docs/PLAN.md section 5). Level 1 is
    // the emitter's own module-body indent, used regardless of that option.
    std::string indent(int level) const
    {
        // A braced list would pick std::string's initializer_list<char> constructor, not the fill
        // constructor needed here, narrowing the count to a char.
        // NOLINTNEXTLINE(modernize-return-braced-init-list)
        return std::string(static_cast<std::size_t>(level) *
                               static_cast<std::size_t>(style.indent_width),
                           style.indent_char);
    }

    // The comment lines between 'line' and the code before it, each only ever once.
    std::string lead(int line, int level)
    {
        std::string out;
        if (!comments || line <= 0) {
            return out;
        }
        auto code = comments->code.lower_bound(line);
        int after = code == comments->code.begin() ? 0 : *std::prev(code);
        for (auto it = comments->own.upper_bound(after);
             it != comments->own.end() && it->first < line; ++it) {
            if (led.insert(it->first).second) {
                out += indent(level) + comment_text(it->second) + "\n";
            }
        }
        return out;
    }

    // The comment after the code on 'line', ready to end an output line.
    std::string trail(int line)
    {
        if (!comments || !comments->trailing.contains(line) || !trailed.insert(line).second) {
            return "";
        }
        return "  " + comment_text(comments->trailing.at(line));
    }
};

// Puts a node's comments around the text emitted for it from 'start' on.
void attach(std::string &out, std::size_t start, const std::string &lead, const std::string &trail)
{
    if (!trail.empty()) {
        out.insert(std::min(out.find('\n', start), out.size()), trail);
    }
    out.insert(start, lead);
}

std::string emit_expr(emitter &ctx, const hb::ir::expr &e);

// A module's '#( parameter int NAME = DEFAULT, ... )' list, between name and port list (SV ANSI).
// Empty without generics, so headers are unchanged for designs without them. A generic is a real
// SV 'parameter' (ir::generic), not a literal, so output stays parameterizable.
std::string emit_decl(emitter &ctx, const hb::ir::type &t, std::string_view name);

std::string emit_generic_header(emitter &ctx, std::span<const hb::ir::generic> generics)
{
    if (generics.empty()) {
        return "";
    }
    std::string out = " #(\n";
    for (std::size_t i = 0; i < generics.size(); ++i) {
        out += ctx.lead(generics[i].line, 1);
        if (generics[i].is_typed) {
            out +=
                ctx.indent(1) + "parameter " + emit_decl(ctx, generics[i].kind, generics[i].name);
        } else {
            const char *sv_type = generics[i].is_string    ? "string"
                                  : generics[i].is_boolean ? "bit"
                                                           : "int";
            out += ctx.indent(1) +
                   std::format("parameter {} {}", sv_type, ctx.resolve(generics[i].name));
        }
        if (generics[i].default_expr) {
            out += " = " + emit_expr(ctx, *generics[i].default_expr);
        } else if (!generics[i].default_value.empty()) {
            out += std::format(" = {}", generics[i].default_value);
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

std::string emit_expr(emitter &ctx, const hb::ir::expr &e);
std::string emit_decl(emitter &ctx, const hb::ir::type &t, std::string_view name);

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
        out += (i + 1 < e.literals.size()) ? ", " : "";
    }
    out += std::format("}} {};\n", ctx.resolve(e.name));
    return out;
}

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

// The type-and-name part of a declaration, e.g. 'logic [7:0] name', 'state_t name' or 'name
// [0:15]'. Shared by module signal declarations and record field declarations, which need identical
// type rendering.
std::string emit_decl(emitter &ctx, const hb::ir::type &t, std::string_view name)
{
    std::string out;
    if (!t.enum_type_name.empty()) {
        out = ctx.resolve(t.enum_type_name);
    } else if (!t.record_type_name.empty()) {
        out = ctx.resolve(t.record_type_name);
    } else if (t.is_string) {
        out = "string"; // SV's own dynamic string type; see ir::type::is_string
    } else if (t.is_char) {
        out = "byte"; // SV's own 8-bit character type; see ir::type::is_char
    } else {
        out = "logic";
        if (t.is_signed) {
            out += " signed";
        }
        out += type_suffix(ctx, t);
    }
    out += " " + ctx.resolve(name) + array_suffix(ctx, t);
    return out;
}

// 'typedef struct packed { <field>; ... } name;', one per module record type, after the header.
// Fields are in *reverse* declaration order, matching GHDL's synthesis (first VHDL field at the
// LSBs, confirmed from its RTLIL). VHDL fixes no record bit layout; fields are accessed by name.
std::string array_suffix(emitter &ctx, const hb::ir::type &t);
std::string type_suffix(emitter &ctx, const hb::ir::type &t);

std::string emit_record_typedef(emitter &ctx, const hb::ir::record_type &r)
{
    std::string out = ctx.indent(1) + "typedef struct packed {\n";
    for (auto it = r.fields.rbegin(); it != r.fields.rend(); ++it) {
        if (it->kind.array_depth > 0) {
            // A packed struct can't hold an unpacked array, so the field is a packed one.
            hb::ir::type element = it->kind;
            element.array_depth = 0;
            std::string range = type_suffix(ctx, element);
            std::string decl = emit_decl(ctx, element, it->name);
            std::string dims = array_suffix(ctx, it->kind);
            std::size_t at = range.empty() ? decl.rfind(' ') : decl.find(range);
            out += ctx.indent(2) + decl.substr(0, at) + dims + decl.substr(at) + ";\n";
            continue;
        }
        out += ctx.indent(2) + emit_decl(ctx, it->kind, it->name) + ";\n";
    }
    out += ctx.indent(1) + std::format("}} {};\n", ctx.resolve(r.name));
    return out;
}

std::string emit_port(emitter &ctx, const hb::ir::port &p)
{
    std::string direction = std::format("{:<6} ", port_dir_text(p.dir));
    return direction + emit_decl(ctx, p.kind, p.name);
}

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

std::string emit_expr(emitter &ctx, const hb::ir::expr &e);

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

// The operator form with no enclosing parens, e.g. "a == b" or "{a, b}". emit_expr() adds a "(...)"
// pair when nested in another expression; emit_condition() uses the bare form, since 'if (...)'
// already supplies the parens.
std::string emit_binary_bare(emitter &ctx, const hb::ir::expr &e)
{
    if (e.bop == hb::ir::binary_op::CONCAT) {
        return std::format("{{{}, {}}}", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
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
        return std::format("{}'b{}", e.text.size(), e.text);
    case hb::ir::expr_kind::STRING_CONST:
        return std::format("\"{}\"", escape_string(e.text));
    case hb::ir::expr_kind::FILL:
        // e.a is guaranteed to be bit_const by IR lowering; SV's unsized
        // fill literal ('0, '1, 'x, 'z) replicates it to the target's
        // width.
        return std::format("'{}", e.a->text);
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
    case hb::ir::expr_kind::SIGNED_CAST:
        return std::format("$signed({})", emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::SIZE_CAST: {
        bool plain = e.text == "int" ||
                     (!e.text.empty() && e.text.find_first_not_of("0123456789") == e.text.npos);
        std::string width = e.b     ? "(" + emit_expr(ctx, *e.b) + ")"
                            : plain ? std::string(e.text)
                                    : "(" + std::string(e.text) + ")";
        return std::format("{}'({})", width, emit_expr(ctx, *e.a));
    }
    case hb::ir::expr_kind::RESIZE:
        return std::format("{}'({})", e.width, emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::REPLICATE:
        return std::format("{{{}{{{}}}}}", e.replicate_count, emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::SLICE:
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
    case hb::ir::expr_kind::FIELD:
        return std::format("{}.{}", emit_expr(ctx, *e.a), ctx.resolve(e.text));
    case hb::ir::expr_kind::CALL: {
        std::string args;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            args += emit_expr(ctx, *e.args[i]);
            args += (i + 1 < e.args.size()) ? ", " : "";
        }
        return std::format("{}({})", ctx.ref(e.text), args);
    }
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
    }
    return ""; // unreachable
}

// For a top-level 'if'/'elsif' condition: 'if (...)' already supplies
// the enclosing parens, so a binary condition doesn't need its own.
std::string emit_condition(emitter &ctx, const hb::ir::expr &e)
{
    if (e.kind == hb::ir::expr_kind::BINARY && e.bop != hb::ir::binary_op::CONCAT) {
        return emit_binary_bare(ctx, e);
    }
    return emit_expr(ctx, e);
}

void emit_stmts(emitter &ctx, std::string &out, std::span<hb::ir::stmt *> stmts, bool sequential,
                int level);

void emit_if(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    for (std::size_t i = 0; i < s.branches.size(); ++i) {
        const hb::ir::if_branch &b = s.branches[i];
        std::size_t start = out.size();
        if (i == 0) {
            out += ctx.indent(level) + "if (" + emit_condition(ctx, *b.condition) + ") begin\n";
        } else if (b.condition) {
            out += ctx.indent(level) + "end else if (" + emit_condition(ctx, *b.condition) +
                   ") begin\n";
        } else {
            out += ctx.indent(level) + "end else begin\n";
        }
        // A later branch's comments go inside it: above 'end else' they'd read as the previous
        // one's.
        if (i != 0) {
            std::string lead = ctx.lead(b.line, level + 1);
            std::string trail = ctx.trail(b.line);
            attach(out, start, "", trail);
            out += lead;
        }
        emit_stmts(ctx, out, b.body, sequential, level + 1);
    }
    out += ctx.indent(level) + "end\n";
}

void emit_case(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    out += ctx.indent(level) + "case (" + emit_expr(ctx, *s.selector) + ")\n";
    for (const hb::ir::case_choice &c : s.cases) {
        std::string lead = ctx.lead(c.line, level + 1);
        std::string trail = ctx.trail(c.line);
        std::size_t start = out.size();
        bool is_fallback = s.has_spare_codes && !sequential && &c == &s.cases.back();
        if (c.is_others || is_fallback) {
            out += ctx.indent(level + 1) + "default: begin\n";
        } else {
            std::string labels;
            for (std::size_t i = 0; i < c.values.size(); ++i) {
                labels += emit_expr(ctx, *c.values[i]);
                if (i + 1 < c.values.size()) {
                    labels += ", ";
                }
            }
            out += ctx.indent(level + 1) + labels + ": begin\n";
        }
        attach(out, start, lead, trail);
        emit_stmts(ctx, out, c.body, sequential, level + 2);
        out += ctx.indent(level + 1) + "end\n";
    }
    if (s.has_spare_codes && sequential) {
        out += ctx.indent(level + 1) + "default: begin\n" + ctx.indent(level + 1) + "end\n";
    }
    out += ctx.indent(level) + "endcase\n";
}

void emit_stmt_text(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential,
                    int level)
{
    switch (s.kind) {
    case hb::ir::stmt_kind::ASSIGN: {
        // A variable is always blocking, matching VHDL's immediate-update
        // semantics for it, regardless of which kind of process it is in.
        bool nonblocking = sequential && !s.is_variable;
        std::string target = s.target_expr ? emit_expr(ctx, *s.target_expr) : ctx.ref(s.target);
        if (s.index) {
            target += std::format("[{}]", emit_expr(ctx, *s.index));
        } else if (!s.field.empty()) {
            target += "." + ctx.resolve(s.field);
        }
        out += ctx.indent(level) + target + (nonblocking ? " <= " : " = ") +
               emit_expr(ctx, *s.value) + ";\n";
        return;
    }
    case hb::ir::stmt_kind::IF_STMT:
        emit_if(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::CASE_STMT:
        emit_case(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::ASSERT_STMT: {
        const char *fn = "$error";
        bool is_fatal = false;
        switch (s.assert_severity) {
        case hb::ir::severity_level::NOTE:
            fn = "$info";
            break;
        case hb::ir::severity_level::WARNING:
            fn = "$warning";
            break;
        case hb::ir::severity_level::ERROR:
            fn = "$error";
            break;
        case hb::ir::severity_level::FAILURE:
            fn = "$fatal";
            is_fatal = true;
            break;
        }
        std::string message = "\"" + escape_string(s.assert_message) + "\"";
        for (const hb::ir::expr *arg : s.assert_args) {
            message += ", " + emit_expr(ctx, *arg);
        }
        out += ctx.indent(level) + "assert (" + emit_condition(ctx, *s.value) + ") else " + fn +
               "(" + (is_fatal ? "1, " : "") + message + ");\n";
        return;
    }
    case hb::ir::stmt_kind::LOOP_BREAK:
        out += ctx.indent(level) + "break;\n";
        return;
    case hb::ir::stmt_kind::LOOP_CONTINUE:
        out += ctx.indent(level) + "continue;\n";
        return;
    case hb::ir::stmt_kind::FOR_LOOP: {
        std::string var = ctx.resolve(s.loop_var);
        std::string first =
            s.loop_first_expr ? emit_expr(ctx, *s.loop_first_expr) : std::to_string(s.loop_first);
        std::string last =
            s.loop_last_expr ? emit_expr(ctx, *s.loop_last_expr) : std::to_string(s.loop_last);
        out += ctx.indent(level) + std::format("for (int {} = {}; {} {} {}; {}{}) begin\n", var,
                                               first, var, s.loop_ascending ? "<=" : ">=", last,
                                               var, s.loop_ascending ? "++" : "--");
        auto outer = ctx.declared;
        ctx.declare(s.loop_var);
        emit_stmts(ctx, out, s.body, sequential, level + 1);
        ctx.declared = std::move(outer);
        out += ctx.indent(level) + "end\n";
        return;
    }
    case hb::ir::stmt_kind::RETURN_STMT:
        out += ctx.indent(level) + "return " + emit_expr(ctx, *s.value) + ";\n";
        return;
    case hb::ir::stmt_kind::PROCEDURE_CALL: // only the Verilog front end makes these
    case hb::ir::stmt_kind::WHILE_LOOP:
        return;
    }
}

void emit_stmts(emitter &ctx, std::string &out, std::span<hb::ir::stmt *> stmts, bool sequential,
                int level)
{
    for (const hb::ir::stmt *s : stmts) {
        std::string lead = ctx.lead(s->line, level);
        std::string trail = ctx.trail(s->line);
        std::size_t start = out.size();
        emit_stmt_text(ctx, out, *s, sequential, level);
        attach(out, start, lead, trail);
    }
}

// A direct entity instantiation: 'module_name #( .G(v), ... ) label ( .port(actual), ... );'
// (docs/CHECKLIST.md M4). '#( ... )' is omitted without a generic map (defaults apply, as in VHDL).
// Ports are always named (lowering resolved positional ones); 'open' becomes an empty `.port()`.
std::string emit_instance(emitter &ctx, const hb::ir::instance &inst)
{
    std::string out = ctx.indent(1) + ctx.resolve(inst.module_name);
    if (!inst.generics.empty()) {
        out += " #(\n";
        for (std::size_t i = 0; i < inst.generics.size(); ++i) {
            out += ctx.indent(2) + std::format(".{}({})", ctx.resolve(inst.generics[i].name),
                                               emit_expr(ctx, *inst.generics[i].actual));
            out += (i + 1 < inst.generics.size()) ? ",\n" : "\n";
        }
        out += ctx.indent(1) + ")";
    }
    out += " " + ctx.resolve(inst.label) + " (\n";
    for (std::size_t i = 0; i < inst.ports.size(); ++i) {
        const hb::ir::connection &c = inst.ports[i];
        out += ctx.indent(2) + std::format(".{}({})", ctx.resolve(c.name),
                                           c.actual ? emit_expr(ctx, *c.actual) : "");
        out += (i + 1 < inst.ports.size()) ? ",\n" : "\n";
    }
    out += ctx.indent(1) + ");\n";
    return out;
}

// A 'function <name> (<params>) return <type> ... end;' (docs/CHECKLIST.md M4's "subprograms"),
// emitted as a separate 'function automatic' with its locals inside it (never hoisted, see
// ir::function). Its body reuses emit_stmts; 'return' maps directly to SV's 'return'.
void emit_locals(emitter &ctx, std::string &out, std::span<hb::ir::signal> locals)
{
    for (const hb::ir::signal &local : locals) {
        ctx.declare(local.name);
        out += ctx.indent(2) + emit_decl(ctx, local.kind, local.name) + ";\n";
    }
}

std::string emit_region(emitter &ctx, const hb::ir::region &r);

// An SV generate block per arm: 'if (..) begin : label .. end else ..'.
std::string emit_generate(emitter &ctx, const hb::ir::generate &g)
{
    std::string label = ctx.resolve(g.label);
    std::string out;
    for (std::size_t i = 0; i < g.arms.size(); ++i) {
        const hb::ir::generate_arm &arm = g.arms[i];
        std::string head = i == 0 ? ctx.indent(1) : " else ";
        if (!g.genvar.empty()) {
            std::string var = ctx.resolve(g.genvar);
            head += std::format(
                "for (genvar {} = {}; {} {} {}; {}{}) ", var, emit_expr(ctx, *g.first), var,
                g.ascending ? "<=" : ">=", emit_expr(ctx, *g.last), var, g.ascending ? "++" : "--");
        } else if (arm.condition) {
            head += "if (" + emit_expr(ctx, *arm.condition) + ") ";
        } else if (i == 0) {
            head += "if (1) ";
        }
        out += head + "begin : " + label + "\n";

        auto outer = ctx.declared;
        if (!g.genvar.empty()) {
            ctx.declare(g.genvar);
        }
        std::string body;
        for (const hb::ir::localparam &p : arm.body.localparams) {
            ctx.declare(p.name);
            body +=
                ctx.indent(1) + std::format("localparam {} = {};\n", emit_decl(ctx, p.kind, p.name),
                                            emit_expr(ctx, *p.value));
        }
        for (const hb::ir::signal &s : arm.body.signals) {
            ctx.declare(s.name);
        }
        body += emit_region(ctx, arm.body);
        ctx.declared = std::move(outer);

        // The block's contents sit one level further in than a module's own.
        for (std::size_t start = 0; start < body.size();) {
            std::size_t end = body.find('\n', start);
            std::string line = body.substr(start, end - start);
            out += line.empty() ? "\n" : ctx.indent(1) + line + "\n";
            start = end + 1;
        }
        out += ctx.indent(1) + "end";
    }
    return out + "\n";
}

std::string emit_region(emitter &ctx, const hb::ir::region &r)
{
    std::string out;
    for (std::size_t i = 0; i < r.signals.size(); ++i) {
        const hb::ir::signal &s = r.signals[i];
        out += ctx.lead(s.line, 1);
        out += ctx.indent(1) + emit_decl(ctx, s.kind, s.name);
        if (!s.init_values.empty()) {
            // SV's own unpacked-array literal initializer (docs/
            // CHECKLIST.md M4's "memory init"): '= '{v0, v1, ..}'.
            bool whole = s.init_values[0]->kind == hb::ir::expr_kind::PATTERN;
            out += whole ? " = " : " = '{";
            std::string values;
            for (const hb::ir::expr *value : s.init_values) {
                append_item(values, emit_expr(ctx, *value));
            }
            out += values + (whole ? "" : "}");
        }
        // No pre-size initializer here, unlike a function local: a module-level 'string' signal
        // is always driven by a continuous assign or process, so supported code never needs one
        // (CONTASSINIT rejects an initializer alongside a continuous assignment).
        out += ";";
        if (i + 1 == r.signals.size() || r.signals[i + 1].line != s.line) {
            out += ctx.trail(s.line);
        }
        out += "\n";
    }
    if (!r.signals.empty()) {
        out += "\n";
    }

    for (const hb::ir::process &p : r.processes) {
        std::string lead = ctx.lead(p.line, 1);
        lead += ctx.lead(p.clock_line, 1);
        std::string trail = ctx.trail(p.line);
        std::size_t start = out.size();
        if (p.kind != hb::ir::process_kind::FF) {
            bool latch = p.kind == hb::ir::process_kind::LATCH;
            out += ctx.indent(1) + (latch ? "always_latch begin\n" : "always_comb begin\n");
            emit_locals(ctx, out, p.locals);
            emit_stmts(ctx, out, p.body, false, 2);
            out += ctx.indent(1) + "end\n\n";
        } else {
            std::string_view edge = p.edge == hb::ir::clock_edge::POS ? "posedge" : "negedge";
            std::string events = std::format("{} {}", edge, ctx.ref(p.clock));
            for (const hb::ir::async_control &reset : p.resets) {
                events += reset.edge == hb::ir::clock_edge::POS ? " or posedge " : " or negedge ";
                events += ctx.ref(reset.signal);
            }
            out += ctx.indent(1) + std::format("always_ff @({}) begin\n", events);
            emit_locals(ctx, out, p.locals);
            emit_stmts(ctx, out, p.body, true, 2);
            out += ctx.indent(1) + "end\n\n";
        }
        attach(out, start, lead, trail);
    }

    for (const hb::ir::concurrent_assign &a : r.assigns) {
        std::string target = a.target_expr ? emit_expr(ctx, *a.target_expr) : ctx.ref(a.target);
        if (a.index) {
            target += std::format("[{}]", emit_expr(ctx, *a.index));
        } else if (!a.field.empty()) {
            target += "." + ctx.resolve(a.field);
        }
        std::string lead = ctx.lead(a.line, 1);
        std::string trail = ctx.trail(a.line);
        std::size_t start = out.size();
        out += ctx.indent(1) + std::format("assign {} = {};\n", target, emit_expr(ctx, *a.value));
        attach(out, start, lead, trail);
    }

    if (!r.instances.empty() && (!r.assigns.empty() || !r.processes.empty())) {
        out += "\n";
    }
    for (const hb::ir::instance &inst : r.instances) {
        std::string lead = ctx.lead(inst.line, 1);
        std::string trail = ctx.trail(inst.line);
        std::size_t start = out.size();
        out += emit_instance(ctx, inst);
        attach(out, start, lead, trail);
    }

    for (const hb::ir::generate *g : r.generates) {
        std::string lead = ctx.lead(g->line, 1);
        std::string trail = ctx.trail(g->line);
        std::size_t start = out.size();
        out += emit_generate(ctx, *g);
        attach(out, start, lead, trail);
    }
    for (const hb::ir::expr *check : r.width_checks) {
        std::string name = std::format("hb_width_{}", ctx.width_checks++);
        out += ctx.indent(1) + std::format("if (!({})) begin : {}\n", emit_expr(ctx, *check), name);
        out += ctx.indent(2) + "$error(\"a resize here would truncate a signed value\");\n";
        out += ctx.indent(1) + "end\n";
    }
    return out;
}

std::string emit_function(emitter &ctx, const hb::ir::function &f)
{
    // It may come from a package file, whose line numbers mean nothing here.
    const hb::common::comment_table *comments = std::exchange(ctx.comments, nullptr);
    auto module_names = ctx.declared;
    for (const hb::ir::param &p : f.params) {
        ctx.declare(p.name);
    }
    for (const hb::ir::signal &local : f.locals) {
        ctx.declare(local.name);
    }
    std::string out = ctx.indent(1) + "function automatic " + emit_decl(ctx, f.return_type, "") +
                      ctx.resolve(f.name) + "(";
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        out += "input " + emit_decl(ctx, f.params[i].kind, f.params[i].name);
        out += (i + 1 < f.params.size()) ? ", " : "";
    }
    out += ");\n";
    for (const hb::ir::signal &local : f.locals) {
        out += ctx.indent(2) + emit_decl(ctx, local.kind, local.name) +
               string_pre_size_initializer(local.kind) + ";\n";
    }
    emit_stmts(ctx, out, f.body, /*sequential=*/false, 2);
    out += ctx.indent(1) + "endfunction\n";
    ctx.declared = std::move(module_names);
    ctx.comments = comments;
    return out;
}

std::string with_line_endings(const emitter &ctx, std::string out)
{
    if (!ctx.style.crlf) {
        return out;
    }
    // '--style line-ending=crlf': every '\n' becomes '\r\n'. Applied once, at the end, since
    // every line ending in the output passes through here.
    std::string crlf_out;
    crlf_out.reserve(out.size());
    for (char c : out) {
        if (c == '\n') {
            crlf_out += '\r';
        }
        crlf_out += c;
    }
    return crlf_out;
}

} // namespace

std::string emit_systemverilog(const hb::ir::module &m, std::string_view source_file,
                               std::vector<name_mapping> *name_map, const style_options &style,
                               const hb::common::comment_table *comments)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;
    ctx.comments = comments;
    for (const auto &g : m.generics) {
        ctx.declare(g.name);
    }
    for (const auto &p : m.ports) {
        ctx.declare(p.name);
    }
    for (const auto &s : m.signals) {
        ctx.declare(s.name);
    }
    for (const auto &p : m.localparams) {
        ctx.declare(p.name);
    }
    for (const auto &f : m.functions) {
        ctx.declare(f.name);
    }

    std::string out =
        std::format("// Generated by hdlbridge 0.0.0 from {}. Do not edit by hand.\n", source_file);

    if (comments && !comments->code.empty()) {
        out += ctx.lead(*comments->code.begin(), 0); // the file's own header
    }
    out += ctx.lead(m.line, 0);
    std::string module_trail = ctx.trail(m.line);
    std::string generic_header;
    for (std::string_view package : m.imports) {
        generic_header += std::format(" import {}::*;", ctx.resolve(package));
    }
    generic_header += emit_generic_header(ctx, m.generics);
    std::size_t header = out.size();
    if (m.ports.empty()) {
        out += std::format("module {}{};\n", ctx.resolve(m.name), generic_header);
    } else {
        out += std::format("module {}{} (\n", ctx.resolve(m.name), generic_header);
        for (std::size_t i = 0; i < m.ports.size(); ++i) {
            out += ctx.lead(m.ports[i].line, 1);
            out += ctx.indent(1) + emit_port(ctx, m.ports[i]);
            out += (i + 1 < m.ports.size()) ? "," : "";
            if (i + 1 == m.ports.size() || m.ports[i + 1].line != m.ports[i].line) {
                out += ctx.trail(m.ports[i].line);
            }
            out += "\n";
        }
        out += ");\n";
    }
    attach(out, header, "", module_trail);
    out += ctx.lead(m.architecture_line, 1);

    for (const hb::ir::enum_type &e : m.enum_types) {
        out += emit_enum_typedef(ctx, e);
    }
    if (!m.enum_types.empty()) {
        out += "\n";
    }

    // Record types, functions and localparams interleave in declaration order: a record's
    // width may use a localparam, and a function may use the record.
    std::size_t next_param = 0;
    std::size_t next_record = 0;
    auto emit_records = [&](std::size_t functions) {
        while (next_record < m.record_types.size() &&
               m.record_types[next_record].after_localparams <= next_param &&
               m.record_types[next_record].after_functions <= functions) {
            out += emit_record_typedef(ctx, m.record_types[next_record++]);
        }
    };
    for (std::size_t i = 0; i <= m.functions.size(); ++i) {
        emit_records(i);
        while (next_param < m.localparams.size() && m.localparams[next_param].function_index == i) {
            const hb::ir::localparam &p = m.localparams[next_param++];
            std::string lead = ctx.lead(p.line, 1);
            std::string trail = ctx.trail(p.line);
            std::size_t start = out.size();
            out +=
                ctx.indent(1) + std::format("localparam {} = {};\n", emit_decl(ctx, p.kind, p.name),
                                            emit_expr(ctx, *p.value));
            attach(out, start, lead, trail);
            emit_records(i);
        }
        if (i < m.functions.size()) {
            out += emit_function(ctx, m.functions[i]);
        }
    }
    while (next_record < m.record_types.size()) {
        out += emit_record_typedef(ctx, m.record_types[next_record++]);
    }
    if (!m.functions.empty() || !m.localparams.empty() || !m.record_types.empty()) {
        out += "\n";
    }

    std::vector<std::string> checks; // each condition once
    for (const hb::ir::expr *check : m.elaboration_checks) {
        std::string text = emit_expr(ctx, *check);
        if (std::find(checks.begin(), checks.end(), text) == checks.end()) {
            checks.push_back(std::move(text));
        }
    }
    for (std::size_t i = 0; i < checks.size(); ++i) {
        out += ctx.indent(1) + std::format("if (!({})) begin : hb_check_{}\n", checks[i], i);
        out += ctx.indent(2) + "$error(\"converted for other generic values than these\");\n";
        out += ctx.indent(1) + "end\n";
    }
    if (!m.elaboration_checks.empty()) {
        out += "\n";
    }

    out += emit_region(ctx, m);
    out += "endmodule\n";
    return with_line_endings(ctx, std::move(out));
}

std::string emit_type_package(const hb::ir::type_package &package, std::string_view source_file,
                              std::vector<name_mapping> *name_map, const style_options &style)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;

    std::string out =
        std::format("// Generated by hdlbridge 0.0.0 from {}. Do not edit by hand.\n", source_file);
    out += std::format("package {};\n", ctx.resolve(package.name));
    for (const hb::ir::enum_type &e : package.enum_types) {
        out += emit_enum_typedef(ctx, e);
    }
    for (const hb::ir::record_type &r : package.record_types) {
        out += emit_record_typedef(ctx, r);
    }
    out += "endpackage\n";
    return with_line_endings(ctx, std::move(out));
}

} // namespace hb::emit
