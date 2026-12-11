// sv_emitter.cpp - renders an IR module as SystemVerilog text.
// SPDX-License-Identifier: Apache-2.0
#include "emit/sv_emitter.hpp"

#include <format>
#include <unordered_map>
#include <unordered_set>

namespace hb::emit
{

namespace
{

// A practical subset of SystemVerilog/Verilog keywords: the ones a VHDL
// RTL signal, port or variable name is actually likely to collide with.
// Not the full grammar (there is no single authoritative list of all of
// it worth hand-maintaining here); extend this as a real design hits a
// gap, per docs/PLAN.md section 7's "build the default first" approach.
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

// Per-module emitter state: tracks every identifier this module has had
// to rename so far (so a name is escaped the same way everywhere it is
// used, and only once), and where to record it for `--name-map`.
struct emitter {
    std::unordered_map<std::string_view, std::string> renamed;
    std::vector<name_mapping> *name_map = nullptr;
    style_options style;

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

    // One indent level's worth of text ('--style indent'/'indent-char',
    // docs/PLAN.md section 5); level 1 is this emitter's own pre-
    // existing module-body indent, used throughout regardless of this
    // option ever being given.
    std::string indent(int level) const
    {
        // A braced list here picks std::string's initializer_list<char>
        // constructor instead of the fill constructor this needs,
        // narrowing the count down to a char.
        // NOLINTNEXTLINE(modernize-return-braced-init-list)
        return std::string(static_cast<std::size_t>(level) *
                               static_cast<std::size_t>(style.indent_width),
                           style.indent_char);
    }
};

// A module's '#( parameter int NAME = DEFAULT, ... )' parameter port
// list, right after its name and before its own port list (SV's ANSI
// header syntax) -- empty when the module has no generics, so the
// header stays exactly as it was for every design that doesn't use one.
// A generic is a real SV 'parameter' (ir::generic), never folded into a
// literal the way a package constant already (acceptably) is, so the
// output stays genuinely parameterizable, matching docs/PLAN.md's
// 'generic-width: keep' default.
std::string emit_generic_header(emitter &ctx, std::span<const hb::ir::generic> generics)
{
    if (generics.empty()) {
        return "";
    }
    std::string out = " #(\n";
    for (std::size_t i = 0; i < generics.size(); ++i) {
        const char *sv_type = generics[i].is_boolean ? "bit" : "int";
        out +=
            ctx.indent(1) + std::format("parameter {} {} = {}", sv_type,
                                        ctx.resolve(generics[i].name), generics[i].default_value);
        out += (i + 1 < generics.size()) ? ",\n" : "\n";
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

// A 'string'-typed local or signal's own pre-size initializer, e.g.
// ' = {8{" "}}' -- needed only because SV's own 'string', unlike VHDL's
// declared-length one, never auto-extends on an indexed write (see
// lower.cpp's lowerer::resolve_string_length, which is what resolves
// `t.width` to the declared length for exactly this, reusing that field
// since it's otherwise meaningless for a 'string'). Empty when
// `t.width <= 0`: an unresolved or genuinely unconstrained 'string'
// (e.g. a subprogram parameter) never gets or needs one.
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
    case hb::ir::port_dir::input:
        return "input";
    case hb::ir::port_dir::output:
        return "output";
    case hb::ir::port_dir::inout:
        return "inout";
    }
    return "input"; // unreachable
}

std::string type_suffix(const hb::ir::type &t)
{
    if (!t.width_expr.empty()) {
        return std::format(" [{}:0]", t.width_expr);
    }
    if (t.width <= 1) {
        return "";
    }
    return std::format(" [{}:0]", t.width - 1);
}

// An unpacked array dimension, e.g. ' [0:15]' for a 16-element memory --
// goes *after* the declared name, unlike a packed `type_suffix`, which
// goes before it (SV's own unpacked-array declaration syntax).
std::string array_suffix(const hb::ir::type &t)
{
    if (t.array_depth <= 0) {
        return "";
    }
    return std::format(" [0:{}]", t.array_depth - 1);
}

// 'typedef enum logic [W-1:0] { LIT0, LIT1, ... } name;', one per module
// enum type, emitted right after the module header so every signal's
// declaration (the only place one is used; enum-typed ports are
// rejected during lowering, see lower.cpp's run()) can simply name the
// type instead of a bare 'logic [..]'.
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

// The type-and-name part of a declaration, e.g. 'logic [7:0] name',
// 'state_t name' or 'name [0:15]' -- shared between a module's own
// signal declarations and a record type's own field declarations,
// which need the exact same type rendering.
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
        out += type_suffix(t);
    }
    out += " " + ctx.resolve(name) + array_suffix(t);
    return out;
}

// 'typedef struct packed { <field>; ... } name;', one per module record
// type, emitted right after the module header (same place and reason as
// emit_enum_typedef: record-typed ports are rejected during lowering,
// see lower.cpp's run(), so only a signal's own declaration ever needs
// it).
// Fields are emitted in *reverse* declaration order. SV's packed-struct
// rule places the first declared member at the most significant bits;
// VHDL itself defines no bit layout for a record at all (it's a pure
// name-indexed aggregate), but GHDL's own synthesis, when it has to pick
// one, places the first declared field at the *least* significant bits
// -- confirmed directly by inspecting its synthesized RTLIL. Matching
// that specific, real convention (not a universal VHDL guarantee, since
// there isn't one) is what makes a record signal's bits line up with
// GHDL's own, which is exactly what this project's own verification
// pipeline (and anyone else cross-checking against GHDL) needs; field
// access is always by name on both sides regardless, so this is purely
// about the two tools agreeing on one internal signal's raw bit order,
// not about any behavior a VHDL program could itself observe.
std::string emit_record_typedef(emitter &ctx, const hb::ir::record_type &r)
{
    std::string out = ctx.indent(1) + "typedef struct packed {\n";
    for (auto it = r.fields.rbegin(); it != r.fields.rend(); ++it) {
        out += ctx.indent(2) + emit_decl(ctx, it->kind, it->name) + ";\n";
    }
    out += ctx.indent(1) + std::format("}} {};\n", ctx.resolve(r.name));
    return out;
}

std::string emit_port(emitter &ctx, const hb::ir::port &p)
{
    // No enum_type_name branch here: lowering rejects an enum-typed port
    // outright (see lower.cpp's run()), so a port never has one.
    std::string decl = std::format("{:<6} logic", port_dir_text(p.dir));
    if (p.kind.is_signed) {
        decl += " signed";
    }
    decl += type_suffix(p.kind);
    decl += " ";
    decl += ctx.resolve(p.name);
    decl += array_suffix(p.kind);
    return decl;
}

// Every binary/unary operator except concatenation (which uses SV's
// {a, b} syntax) and nand/nor (SV has no binary nand/nor operator, only
// unary reductions) maps directly to one SV operator.
std::string_view binary_op_text(hb::ir::binary_op op)
{
    switch (op) {
    case hb::ir::binary_op::add:
        return "+";
    case hb::ir::binary_op::sub:
        return "-";
    case hb::ir::binary_op::mul:
        return "*";
    case hb::ir::binary_op::div:
        return "/";
    case hb::ir::binary_op::rem:
        return "%";
    case hb::ir::binary_op::shl:
        return "<<";
    case hb::ir::binary_op::shr:
        return ">>>";
    case hb::ir::binary_op::concat:
        return ""; // emitted specially, see emit_expr
    case hb::ir::binary_op::eq:
        return "==";
    case hb::ir::binary_op::neq:
        return "!=";
    case hb::ir::binary_op::lt:
        return "<";
    case hb::ir::binary_op::lte:
        return "<=";
    case hb::ir::binary_op::gt:
        return ">";
    case hb::ir::binary_op::gte:
        return ">=";
    case hb::ir::binary_op::logical_and:
        return "&";
    case hb::ir::binary_op::logical_or:
        return "|";
    case hb::ir::binary_op::logical_xor:
        return "^";
    case hb::ir::binary_op::logical_nand:
    case hb::ir::binary_op::logical_nor:
        return ""; // both emitted specially, see emit_binary_bare
    case hb::ir::binary_op::logical_xnor:
        return "^~";
    }
    return ""; // unreachable
}

std::string emit_expr(emitter &ctx, const hb::ir::expr &e);

// The operator form with no enclosing parens, e.g. "a == b" or "{a, b}".
// emit_expr() wraps this in an extra "(...)" pair when a binary
// expression is nested inside another expression; emit_condition() uses
// the bare form directly, since 'if (...)' already supplies that pair.
std::string emit_binary_bare(emitter &ctx, const hb::ir::expr &e)
{
    if (e.bop == hb::ir::binary_op::concat) {
        return std::format("{{{}, {}}}", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    }
    if (e.bop == hb::ir::binary_op::logical_nand) {
        return std::format("~({} & {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    }
    if (e.bop == hb::ir::binary_op::logical_nor) {
        return std::format("~({} | {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    }
    return std::format("{} {} {}", emit_expr(ctx, *e.a), binary_op_text(e.bop),
                       emit_expr(ctx, *e.b));
}

std::string emit_expr(emitter &ctx, const hb::ir::expr &e)
{
    switch (e.kind) {
    case hb::ir::expr_kind::name:
        return ctx.resolve(e.text);
    case hb::ir::expr_kind::bit_const:
        return std::format("1'b{}", e.text);
    case hb::ir::expr_kind::int_const:
        return std::string(e.text);
    case hb::ir::expr_kind::bit_vector_const:
        return std::format("{}'b{}", e.text.size(), e.text);
    case hb::ir::expr_kind::string_const:
        return std::format("\"{}\"", escape_string(e.text));
    case hb::ir::expr_kind::fill:
        // e.a is guaranteed to be bit_const by IR lowering; SV's unsized
        // fill literal ('0, '1, 'x, 'z) replicates it to the target's
        // width.
        return std::format("'{}", e.a->text);
    case hb::ir::expr_kind::unary:
        switch (e.uop) {
        case hb::ir::unary_op::logical_not:
            return std::format("(~{})", emit_expr(ctx, *e.a));
        case hb::ir::unary_op::negate:
            return std::format("(-{})", emit_expr(ctx, *e.a));
        }
        return ""; // unreachable
    case hb::ir::expr_kind::binary:
        return e.bop == hb::ir::binary_op::concat ? emit_binary_bare(ctx, e)
                                                  : "(" + emit_binary_bare(ctx, e) + ")";
    case hb::ir::expr_kind::signed_cast:
        return std::format("$signed({})", emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::replicate:
        return std::format("{{{}{{{}}}}}", e.replicate_count, emit_expr(ctx, *e.a));
    case hb::ir::expr_kind::slice:
        return e.slice_hi == e.slice_lo
                   ? std::format("{}[{}]", emit_expr(ctx, *e.a), e.slice_hi)
                   : std::format("{}[{}:{}]", emit_expr(ctx, *e.a), e.slice_hi, e.slice_lo);
    case hb::ir::expr_kind::cond:
        return std::format("({} ? {} : {})", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b),
                           emit_expr(ctx, *e.c));
    case hb::ir::expr_kind::index:
        return std::format("{}[{}]", emit_expr(ctx, *e.a), emit_expr(ctx, *e.b));
    case hb::ir::expr_kind::field:
        return std::format("{}.{}", emit_expr(ctx, *e.a), ctx.resolve(e.text));
    case hb::ir::expr_kind::call: {
        std::string args;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            args += emit_expr(ctx, *e.args[i]);
            args += (i + 1 < e.args.size()) ? ", " : "";
        }
        return std::format("{}({})", ctx.resolve(e.text), args);
    }
    case hb::ir::expr_kind::record_construct: {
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
    if (e.kind == hb::ir::expr_kind::binary && e.bop != hb::ir::binary_op::concat) {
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
        if (i == 0) {
            out += ctx.indent(level) + "if (" + emit_condition(ctx, *b.condition) + ") begin\n";
        } else if (b.condition) {
            out += ctx.indent(level) + "end else if (" + emit_condition(ctx, *b.condition) +
                   ") begin\n";
        } else {
            out += ctx.indent(level) + "end else begin\n";
        }
        emit_stmts(ctx, out, b.body, sequential, level + 1);
    }
    out += ctx.indent(level) + "end\n";
}

void emit_case(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    out += ctx.indent(level) + "case (" + emit_expr(ctx, *s.selector) + ")\n";
    for (const hb::ir::case_choice &c : s.cases) {
        if (c.is_others) {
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
        emit_stmts(ctx, out, c.body, sequential, level + 2);
        out += ctx.indent(level + 1) + "end\n";
    }
    out += ctx.indent(level) + "endcase\n";
}

void emit_stmt(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    switch (s.kind) {
    case hb::ir::stmt_kind::assign: {
        // A variable is always blocking, matching VHDL's immediate-update
        // semantics for it, regardless of which kind of process it is in.
        bool nonblocking = sequential && !s.is_variable;
        std::string target = ctx.resolve(s.target);
        if (s.index) {
            target += std::format("[{}]", emit_expr(ctx, *s.index));
        } else if (!s.field.empty()) {
            target += "." + ctx.resolve(s.field);
        }
        out += ctx.indent(level) + target + (nonblocking ? " <= " : " = ") +
               emit_expr(ctx, *s.value) + ";\n";
        return;
    }
    case hb::ir::stmt_kind::if_stmt:
        emit_if(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::case_stmt:
        emit_case(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::assert_stmt: {
        const char *fn = "$error";
        bool is_fatal = false;
        switch (s.assert_severity) {
        case hb::ir::severity_level::note:
            fn = "$info";
            break;
        case hb::ir::severity_level::warning:
            fn = "$warning";
            break;
        case hb::ir::severity_level::error:
            fn = "$error";
            break;
        case hb::ir::severity_level::failure:
            fn = "$fatal";
            is_fatal = true;
            break;
        }
        out += ctx.indent(level) + "assert (" + emit_condition(ctx, *s.value) + ") else " + fn +
               "(" + (is_fatal ? "1, " : "") + "\"" + escape_string(s.assert_message) + "\");\n";
        return;
    }
    case hb::ir::stmt_kind::return_stmt:
        out += ctx.indent(level) + "return " + emit_expr(ctx, *s.value) + ";\n";
        return;
    }
}

void emit_stmts(emitter &ctx, std::string &out, std::span<hb::ir::stmt *> stmts, bool sequential,
                int level)
{
    for (const hb::ir::stmt *s : stmts) {
        emit_stmt(ctx, out, *s, sequential, level);
    }
}

// A direct entity instantiation: 'module_name #( .G(v), ... ) label (
// .port(actual), ... );' (docs/CHECKLIST.md M4's "instances, port
// maps"). The '#( ... )' generic part is left out entirely when the
// instance gave no generic map at all, so a plain instantiation that
// specializes nothing emits exactly the header it would without one --
// an omitted generic there already falls back to the submodule's own
// declared parameter default (ir::instance's own doc comment), matching
// VHDL's generic-default semantics exactly. Every port connection is
// emitted by name (`.port(actual)`), regardless of whether the VHDL
// source used named or positional association: named is unambiguous
// and self-documenting regardless of which the source used, and
// lowering already resolved a positional item to its real declared
// name (see lowerer::lower_association_list). An 'open' port
// (`connection::actual == nullptr`) becomes an explicitly empty
// `.port()`, SV's own "left unconnected" syntax.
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

// A 'function <name> (<params>) return <type> ... end;' declaration
// (docs/CHECKLIST.md M4's "subprograms"), rendered as a genuinely
// separate 'function automatic' -- its own locals stay declared inside
// it (never hoisted to the module the way a process-local variable's
// own are; see ir::function's own doc comment), and its body reuses
// emit_stmts verbatim, down to 'return' itself mapping straight to SV's
// own 'return' statement.
std::string emit_function(emitter &ctx, const hb::ir::function &f)
{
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
    return out;
}

} // namespace

std::string emit_systemverilog(const hb::ir::module &m, std::string_view source_file,
                               std::vector<name_mapping> *name_map, const style_options &style)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;

    std::string out =
        std::format("// Generated by hdlbridge 0.0.0 from {}. Do not edit by hand.\n", source_file);

    std::string generic_header = emit_generic_header(ctx, m.generics);
    if (m.ports.empty()) {
        out += std::format("module {}{};\n", ctx.resolve(m.name), generic_header);
    } else {
        out += std::format("module {}{} (\n", ctx.resolve(m.name), generic_header);
        for (std::size_t i = 0; i < m.ports.size(); ++i) {
            out += ctx.indent(1) + emit_port(ctx, m.ports[i]);
            out += (i + 1 < m.ports.size()) ? ",\n" : "\n";
        }
        out += ");\n";
    }

    for (const hb::ir::enum_type &e : m.enum_types) {
        out += emit_enum_typedef(ctx, e);
    }
    if (!m.enum_types.empty()) {
        out += "\n";
    }

    for (const hb::ir::record_type &r : m.record_types) {
        out += emit_record_typedef(ctx, r);
    }
    if (!m.record_types.empty()) {
        out += "\n";
    }

    for (const hb::ir::function &f : m.functions) {
        out += emit_function(ctx, f);
    }
    if (!m.functions.empty()) {
        out += "\n";
    }

    for (const hb::ir::signal &s : m.signals) {
        out += ctx.indent(1) + emit_decl(ctx, s.kind, s.name);
        if (!s.init_values.empty()) {
            // SV's own unpacked-array literal initializer (docs/
            // CHECKLIST.md M4's "memory init"): '= '{v0, v1, ..}'.
            out += " = '{";
            for (std::size_t i = 0; i < s.init_values.size(); ++i) {
                out += emit_expr(ctx, *s.init_values[i]);
                out += (i + 1 < s.init_values.size()) ? ", " : "";
            }
            out += "}";
        }
        // No string_pre_size_initializer() here, unlike a function's own
        // local (emit_function): a module-level 'string' signal is
        // always either driven by a continuous assignment or a process
        // (SV's own CONTASSINIT rejects an initializer alongside the
        // former, and the latter already runs before anything could read
        // it uninitialized either way), never indexed-written directly
        // the way a function-local can be build up character by
        // character -- nothing in supported code needs one here.
        out += ";\n";
    }
    if (!m.signals.empty()) {
        out += "\n";
    }

    for (const hb::ir::process &p : m.processes) {
        if (p.kind == hb::ir::process_kind::comb) {
            out += ctx.indent(1) + "always_comb begin\n";
            emit_stmts(ctx, out, p.body, false, 2);
            out += ctx.indent(1) + "end\n\n";
        } else {
            std::string_view edge = p.edge == hb::ir::clock_edge::pos ? "posedge" : "negedge";
            out += ctx.indent(1) +
                   std::format("always_ff @({} {}) begin\n", edge, ctx.resolve(p.clock));
            emit_stmts(ctx, out, p.body, true, 2);
            out += ctx.indent(1) + "end\n\n";
        }
    }

    for (const hb::ir::concurrent_assign &a : m.assigns) {
        std::string target = ctx.resolve(a.target);
        if (a.index) {
            target += std::format("[{}]", emit_expr(ctx, *a.index));
        } else if (!a.field.empty()) {
            target += "." + ctx.resolve(a.field);
        }
        out += ctx.indent(1) + std::format("assign {} = {};\n", target, emit_expr(ctx, *a.value));
    }

    if (!m.instances.empty() && (!m.assigns.empty() || !m.processes.empty())) {
        out += "\n";
    }
    for (const hb::ir::instance &inst : m.instances) {
        out += emit_instance(ctx, inst);
    }

    out += "endmodule\n";
    if (ctx.style.crlf) {
        // '--style line-ending=crlf': every '\n' this function ever
        // wrote becomes '\r\n', applied once here instead of at each of
        // the many call sites above -- the one point every line ending
        // in the output passes through regardless of how it got built.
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
    return out;
}

} // namespace hb::emit
