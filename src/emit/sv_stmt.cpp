// sv_stmt.cpp - SystemVerilog and Verilog text for statements, regions and functions.
// SPDX-License-Identifier: Apache-2.0
#include "emit/sv_internal.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <utility>

namespace hb::emit
{

namespace
{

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
    std::string_view head = s.is_unique ? "unique case (" : "case (";
    out += ctx.indent(level) + std::string(head) + emit_expr(ctx, *s.selector) + ")\n";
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

std::string_view severity_word(hb::ir::severity_level level)
{
    switch (level) {
    case hb::ir::severity_level::NOTE:
        return "Note";
    case hb::ir::severity_level::WARNING:
        return "Warning";
    case hb::ir::severity_level::ERROR:
        return "Error";
    case hb::ir::severity_level::FAILURE:
        break;
    }
    return "Failure";
}

void emit_assign(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    // A variable is always blocking, matching VHDL's immediate-update
    // semantics for it, regardless of which kind of process it is in.
    bool nonblocking = sequential && !s.is_variable;
    std::string target = s.target_expr ? emit_expr(ctx, *s.target_expr) : ctx.ref(s.target);
    if (s.index) {
        target += std::format("[{}]", emit_expr(ctx, *s.index));
    } else if (!s.field.empty()) {
        target += "." + ctx.resolve(s.field);
    }
    out += ctx.indent(level) + target + (nonblocking ? " <= " : " = ") + emit_expr(ctx, *s.value) +
           ";\n";
}

// SV: '$info/$warning/$error/$fatal'. Verilog has no severity tasks: print the message, and
// stop on 'failure'.
void emit_assert(emitter &ctx, std::string &out, const hb::ir::stmt &s, int level)
{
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
    if (ctx.verilog) {
        message = "\"" + std::string(severity_word(s.assert_severity)) + ": " +
                  escape_string(s.assert_message) + "\"";
    }
    for (const hb::ir::expr *arg : s.assert_args) {
        message += ", " + emit_expr(ctx, *arg);
    }
    if (ctx.verilog) {
        out += ctx.indent(level) + "if (!(" + emit_condition(ctx, *s.value) + ")) begin\n" +
               ctx.indent(level + 1) + "$display(" + message + ");\n";
        if (is_fatal) {
            out += ctx.indent(level + 1) + "$finish;\n";
        }
        out += ctx.indent(level) + "end\n";
        return;
    }
    out += ctx.indent(level) + "assert (" + emit_condition(ctx, *s.value) + ") else " + fn + "(" +
           (is_fatal ? "1, " : "") + message + ");\n";
}

// A loop's bound as written after 'i <=' or 'i ='. From a Verilog source it may be 'N - 1' of
// an unsigned parameter that is 0, which must end up below the counter, not above everything.
std::string loop_bound(emitter &ctx, const hb::ir::expr &e)
{
    std::string text = emit_expr(ctx, e);
    bool can_wrap = ctx.verilog && ctx.is_case_sensitive && e.kind != hb::ir::expr_kind::INT_CONST;
    return can_wrap ? "$signed(" + text + ")" : text;
}

void emit_for(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential, int level)
{
    std::string var = ctx.resolve(ctx.loop_name(s.loop_var));
    std::string first =
        s.loop_first_expr ? loop_bound(ctx, *s.loop_first_expr) : std::to_string(s.loop_first);
    std::string last =
        s.loop_last_expr ? loop_bound(ctx, *s.loop_last_expr) : std::to_string(s.loop_last);
    std::string step = var + (s.loop_ascending ? "++" : "--");
    if (ctx.verilog) {
        step = std::format("{0} = {0} {1} 1", var, s.loop_ascending ? "+" : "-");
    }
    out += ctx.indent(level) + std::format("for ({}{} = {}; {} {} {}; {}) begin\n",
                                           ctx.verilog ? "" : "int ", var, first, var,
                                           s.loop_ascending ? "<=" : ">=", last, step);
    auto outer = ctx.declared;
    ctx.declare_loop(s.loop_var);
    emit_stmts(ctx, out, s.body, sequential, level + 1);
    ctx.declared = std::move(outer);
    out += ctx.indent(level) + "end\n";
}

void emit_stmt_text(emitter &ctx, std::string &out, const hb::ir::stmt &s, bool sequential,
                    int level)
{
    switch (s.kind) {
    case hb::ir::stmt_kind::ASSIGN:
        emit_assign(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::IF_STMT:
        emit_if(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::CASE_STMT:
        emit_case(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::ASSERT_STMT:
        emit_assert(ctx, out, s, level);
        return;
    case hb::ir::stmt_kind::LOOP_BREAK:
    case hb::ir::stmt_kind::LOOP_CONTINUE:
    case hb::ir::stmt_kind::RETURN_STMT:
        if (ctx.verilog) {
            ctx.fail("'break', 'continue' or 'return' reached the Verilog emitter");
            return;
        }
        if (s.kind == hb::ir::stmt_kind::RETURN_STMT) {
            out += ctx.indent(level) + "return " + emit_expr(ctx, *s.value) + ";\n";
        } else {
            out += ctx.indent(level) +
                   (s.kind == hb::ir::stmt_kind::LOOP_BREAK ? "break;\n" : "continue;\n");
        }
        return;
    case hb::ir::stmt_kind::FOR_LOOP:
        emit_for(ctx, out, s, sequential, level);
        return;
    case hb::ir::stmt_kind::WHILE_LOOP: // only the Verilog front end makes one
        out += ctx.indent(level) + "while (" + emit_condition(ctx, *s.value) + ") begin\n";
        emit_stmts(ctx, out, s.body, sequential, level + 1);
        out += ctx.indent(level) + "end\n";
        return;
    case hb::ir::stmt_kind::PROCEDURE_CALL:
        ctx.fail("a task call reached the emitter; it should have been inlined");
        return;
    }
}

} // namespace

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

namespace
{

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

// Verilog cannot declare a loop variable in the 'for' itself: it is declared at the block's top.
void emit_loop_variables(emitter &ctx, std::string &out, std::span<hb::ir::stmt *> body, int level)
{
    if (!ctx.verilog) {
        return;
    }
    std::vector<std::string_view> seen;
    hb::ir::for_each_stmt(body, [&](const hb::ir::stmt &s) {
        if (s.kind == hb::ir::stmt_kind::FOR_LOOP &&
            std::find(seen.begin(), seen.end(), s.loop_var) == seen.end()) {
            seen.push_back(s.loop_var);
            out += ctx.indent(level) + "integer " + ctx.resolve(ctx.loop_name(s.loop_var)) + ";\n";
        }
    });
}

// The variables a block declares at its top: its locals, and in Verilog the loop variables.
void emit_locals(emitter &ctx, std::string &out, std::span<hb::ir::signal> locals,
                 std::span<hb::ir::stmt *> body, int level)
{
    for (const hb::ir::signal &local : locals) {
        ctx.declare(local.name);
        out += ctx.indent(level) + emit_decl(ctx, local.kind, local.name, net_role::LOCAL) + ";\n";
    }
    emit_loop_variables(ctx, out, body, level);
}

// A Verilog block can declare variables only if it has a name; this gives it one when needed.
std::string block_name(emitter &ctx, std::span<hb::ir::signal> locals,
                       std::span<hb::ir::stmt *> body)
{
    bool declares = !locals.empty();
    hb::ir::for_each_stmt(body, [&](const hb::ir::stmt &s) {
        declares = declares || s.kind == hb::ir::stmt_kind::FOR_LOOP;
    });
    if (!ctx.verilog || !declares) {
        return "";
    }
    return std::format(" : hb_block_{}", ctx.process_blocks++);
}

void names_read(const emitter &ctx, const hb::ir::expr *e, std::unordered_set<std::string> &out)
{
    if (!e) {
        return;
    }
    if (e->kind == hb::ir::expr_kind::NAME) {
        out.insert(ctx.key(e->text));
    }
    hb::ir::for_each_child(*e, [&](const hb::ir::expr &child) { names_read(ctx, &child, out); });
}

// The names read while choosing what a target is: the indexes of `v[i]` or `v[i +: 4]`, not `v`.
void target_reads(const emitter &ctx, const hb::ir::expr *e, std::unordered_set<std::string> &out)
{
    while (e && e->kind != hb::ir::expr_kind::NAME) {
        if (e->kind == hb::ir::expr_kind::INDEX) {
            names_read(ctx, e->b, out);
        }
        names_read(ctx, e->slice_lo_expr, out);
        names_read(ctx, e->slice_hi_expr, out);
        e = e->a;
    }
}

// The names one statement reads, in itself and in the statements it holds.
void statement_reads(const emitter &ctx, std::span<hb::ir::stmt *const> one,
                     std::unordered_set<std::string> &names)
{
    hb::ir::for_each_stmt(one, [&](const hb::ir::stmt &s) {
        for (const hb::ir::expr *e :
             {s.index, s.value, s.selector, s.loop_first_expr, s.loop_last_expr}) {
            names_read(ctx, e, names);
        }
        target_reads(ctx, s.target_expr, names);
        for (const hb::ir::if_branch &b : s.branches) {
            names_read(ctx, b.condition, names);
        }
        for (const hb::ir::case_choice &c : s.cases) {
            for (const hb::ir::expr *value : c.values) {
                names_read(ctx, value, names);
            }
        }
        for (const hb::ir::expr *arg : s.assert_args) {
            names_read(ctx, arg, names);
        }
        if (s.kind == hb::ir::stmt_kind::FOR_LOOP) {
            names.erase(ctx.key(s.loop_var));
        }
    });
}

// Whether every name in `read` is a parameter's or a genvar's. A width can be a text of its own,
// such as '(W-1)'.
bool is_fixed(const emitter &ctx, std::string_view read)
{
    auto is_part = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    for (std::size_t i = 0; i < read.size(); ++i) {
        if (!is_part(read[i])) {
            continue;
        }
        std::size_t end = i;
        while (end < read.size() && is_part(read[end])) {
            ++end;
        }
        std::string word(read.substr(i, end - i));
        bool is_number = std::isdigit(static_cast<unsigned char>(word.front())) != 0;
        if (!is_number && !ctx.constants.contains(word) &&
            std::ranges::find(ctx.active_genvars, word) == ctx.active_genvars.end()) {
            return false;
        }
        i = end;
    }
    return true;
}

// Whether the process looks at any signal: if not, '@*' has nothing to wait for and never runs.
// Parameters, genvars, locals and what the block has just assigned itself can't wake it.
bool reads_signals(const emitter &ctx, const hb::ir::process &p)
{
    std::unordered_set<std::string> names;
    std::unordered_set<std::string> own;
    for (std::size_t i = 0; i < p.body.size(); ++i) {
        std::unordered_set<std::string> read;
        statement_reads(ctx, p.body.subspan(i, 1), read);
        std::erase_if(read, [&](const std::string &n) { return own.contains(n); });
        names.merge(read);
        const hb::ir::stmt &s = *p.body[i];
        if (s.kind == hb::ir::stmt_kind::ASSIGN && !s.target_expr && !s.index && s.field.empty()) {
            own.insert(ctx.key(s.target));
        }
    }
    for (const hb::ir::signal &local : p.locals) {
        names.erase(ctx.key(local.name));
    }
    return std::ranges::any_of(names, [&](const std::string &n) { return !is_fixed(ctx, n); });
}

// Whether a Verilog block that reads nothing needs something to wait on: it drives, which
// synthesis has to see in an 'always', and prints nothing that could then be printed twice.
bool waits_on_once(const emitter &ctx, const hb::ir::process &p)
{
    bool drives = false;
    bool reports = false;
    hb::ir::for_each_stmt(p.body, [&](const hb::ir::stmt &s) {
        drives = drives || s.kind == hb::ir::stmt_kind::ASSIGN;
        reports = reports || s.kind == hb::ir::stmt_kind::ASSERT_STMT;
    });
    return ctx.verilog && p.kind != hb::ir::process_kind::FF && drives && !reports &&
           !reads_signals(ctx, p);
}

} // namespace

// A condition that elaboration must find true. SV has '$error' for it; Verilog-2005 has nothing,
// so a false condition instantiates a module that does not exist, whose name says why.
std::string emit_elaboration_check(emitter &ctx, const std::string &condition,
                                   const std::string &label, std::string_view message)
{
    std::string head = ctx.indent(1) + std::format("if (!({})) begin : {}\n", condition, label);
    if (!ctx.verilog) {
        return head + ctx.indent(2) + std::format("$error(\"{}\");\n", message) + ctx.indent(1) +
               "end\n";
    }
    std::string module = "hb_error_";
    for (char c : message) {
        module += c == ' ' ? '_' : c;
    }
    bool wrap = ctx.generate_depth == 0; // these keywords cannot nest
    return (wrap ? ctx.indent(1) + "generate\n" : "") + head + ctx.indent(2) +
           std::format("{} {}();\n", module, label) + ctx.indent(1) + "end\n" +
           (wrap ? ctx.indent(1) + "endgenerate\n" : "");
}

namespace
{

// Verilog cannot initialize an array where it is declared: an 'initial' block sets each word.
std::string emit_memory_images(emitter &ctx, std::span<const hb::ir::signal> signals)
{
    std::string out;
    for (const hb::ir::signal &s : signals) {
        if (s.init_values.empty()) {
            continue;
        }
        bool is_pattern = s.init_values[0] && s.init_values[0]->kind == hb::ir::expr_kind::PATTERN;
        if (is_pattern || s.kind.array_left_expr || s.kind.array_right_expr) {
            ctx.fail(std::format("the initial value of '{}' is not a plain list of words, which "
                                 "Verilog output needs",
                                 s.name));
            continue;
        }
        if (s.kind.array_depth == 0) {
            out += ctx.indent(1) + std::format("initial {} = {};\n\n", ctx.ref(s.name),
                                               emit_expr(ctx, *s.init_values[0]));
            continue;
        }
        out += ctx.indent(1) + "initial begin\n";
        int step = s.kind.array_descending ? -1 : 1;
        for (std::size_t i = 0; i < s.init_values.size(); ++i) {
            if (!s.init_values[i]) {
                continue; // no value given for this word
            }
            out += ctx.indent(2) + std::format("{}[{}] = {};\n", ctx.ref(s.name),
                                               s.kind.array_left + step * static_cast<int>(i),
                                               emit_expr(ctx, *s.init_values[i]));
        }
        out += ctx.indent(1) + "end\n\n";
    }
    return out;
}

// An SV generate block per arm: 'if (..) begin : label .. end else ..'.
// Every non-empty line of `text` one level further in.
std::string indent_block(emitter &ctx, const std::string &text)
{
    std::string out;
    for (std::size_t start = 0; start < text.size();) {
        std::size_t end = text.find('\n', start);
        std::string line = text.substr(start, end - start);
        out += line.empty() ? "\n" : ctx.indent(1) + line + "\n";
        start = end + 1;
    }
    return out;
}

std::string emit_generate(emitter &ctx, const hb::ir::generate &g)
{
    std::string label = ctx.resolve(g.label);
    std::string out;
    std::string genvar;
    bool wrap = ctx.verilog && ctx.generate_depth == 0; // Verilog-2001 wants the keywords
    if (ctx.verilog && !g.genvar.empty() && ctx.genvars.insert(g.genvar).second) {
        genvar = ctx.indent(1) + "genvar " + ctx.resolve(g.genvar) + ";\n";
    }
    for (std::size_t i = 0; i < g.arms.size(); ++i) {
        const hb::ir::generate_arm &arm = g.arms[i];
        std::string head = i == 0 ? ctx.indent(1) : " else ";
        if (!g.genvar.empty()) {
            std::string var = ctx.resolve(g.genvar);
            std::string step = var + (g.ascending ? "++" : "--");
            if (ctx.verilog) {
                step = std::format("{0} = {0} {1} 1", var, g.ascending ? "+" : "-");
            }
            head += std::format("for ({}{} = {}; {} {} {}; {}) ", ctx.verilog ? "" : "genvar ", var,
                                loop_bound(ctx, *g.first), var,
                                g.ascending ? "<=" : ">=", loop_bound(ctx, *g.last), step);
        } else if (arm.condition) {
            head += "if (" + emit_expr(ctx, *arm.condition) + ") ";
        } else if (i == 0) {
            head += "if (1) ";
        }
        out += head;
        out += "begin : " + (arm.label.empty() ? label : ctx.resolve(arm.label)) + "\n";

        auto outer = ctx.declared;
        auto outer_genvars = ctx.genvars; // those declared inside this block go with it
        if (!g.genvar.empty()) {
            ctx.declare(g.genvar);
            ctx.active_genvars.push_back(ctx.key(g.genvar));
        }
        std::string body;
        for (const hb::ir::localparam &p : arm.body.localparams) {
            ctx.declare(p.name);
            ctx.constants.insert(ctx.key(p.name));
            body += ctx.indent(1) + std::format("localparam {} = {};\n",
                                                emit_decl(ctx, p.kind, p.name, net_role::PARAM),
                                                emit_expr(ctx, *p.value));
        }
        for (const hb::ir::signal &s : arm.body.signals) {
            ctx.declare(s.name);
        }
        for (const hb::ir::function &f : arm.body.functions) {
            ctx.declare(f.name);
            body += emit_function(ctx, f);
        }
        ++ctx.generate_depth;
        body += emit_region(ctx, arm.body);
        --ctx.generate_depth;
        ctx.genvars = std::move(outer_genvars);
        if (!g.genvar.empty()) {
            ctx.active_genvars.pop_back();
        }
        ctx.declared = std::move(outer);

        // The block's contents sit one level further in than a module's own.
        out += indent_block(ctx, body);
        out += ctx.indent(1) + "end";
    }
    out += "\n";
    if (!wrap) {
        return genvar + out;
    }
    return genvar + ctx.indent(1) + "generate\n" + indent_block(ctx, out) + ctx.indent(1) +
           "endgenerate\n";
}

} // namespace

namespace
{

// The starting value written with a declaration: one value, or '{..} for a memory's words. A
// memory set only in part is keyed by index, the rest staying unknown as in the source.
std::string declared_value(emitter &ctx, const hb::ir::signal &s)
{
    const hb::ir::expr *first = s.init_values[0];
    bool is_array = s.kind.array_depth > 0 || s.kind.array_left_expr || s.kind.array_right_expr;
    if (first && (!is_array || first->kind == hb::ir::expr_kind::PATTERN)) {
        return emit_expr(ctx, *first);
    }
    bool has_gaps = std::ranges::any_of(s.init_values, [](const auto *v) { return v == nullptr; });
    int step = s.kind.array_descending ? -1 : 1;
    std::string values;
    for (std::size_t i = 0; i < s.init_values.size(); ++i) {
        if (!s.init_values[i]) {
            continue;
        }
        std::string value = emit_expr(ctx, *s.init_values[i]);
        if (has_gaps) {
            value = std::format("{}: {}", s.kind.array_left + step * static_cast<int>(i), value);
        }
        append_item(values, value);
    }
    if (has_gaps) {
        append_item(values, "default: 'x");
    }
    return "'{" + values + "}";
}

std::string emit_signals(emitter &ctx, const hb::ir::region &r)
{
    std::string out;
    for (std::size_t i = 0; i < r.signals.size(); ++i) {
        const hb::ir::signal &s = r.signals[i];
        out += ctx.lead(s.line, 1);
        out += ctx.indent(1) + emit_decl(ctx, s.kind, s.name);
        if (!s.init_values.empty() && !ctx.verilog) {
            out += " = " + declared_value(ctx, s);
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
    if (ctx.verilog) {
        out += emit_memory_images(ctx, r.signals);
    }
    return out;
}

// A combinational or latching process. Always_comb runs once at time zero, but Verilog's '@*'
// with nothing to wait for never does: an 'initial' block then does the work. One that drives
// something waits on a constant net besides, for synthesis; one that only reports needs neither.
void emit_unclocked(emitter &ctx, std::string &out, const hb::ir::process &p)
{
    bool is_latch = p.kind == hb::ir::process_kind::LATCH;
    std::string head = is_latch ? "always_latch" : "always_comb";
    if (ctx.verilog || p.is_copy) {
        head = "always @*";
    }
    bool is_idle = ctx.verilog && !reads_signals(ctx, p);
    bool drives = false;
    hb::ir::for_each_stmt(p.body, [&](const hb::ir::stmt &s) {
        drives = drives || s.kind == hb::ir::stmt_kind::ASSIGN;
    });
    if (waits_on_once(ctx, p)) {
        head = "always @(hb_once)";
    }
    auto block = [&](const std::string &opening) {
        out += ctx.indent(1) + opening + " begin" + block_name(ctx, p.locals, p.body) + "\n";
        emit_locals(ctx, out, p.locals, p.body, 2);
        emit_stmts(ctx, out, p.body, false, 2);
        out += ctx.indent(1) + "end\n\n";
    };
    if (!is_idle || drives) {
        block(head);
    }
    if (is_idle) {
        block("initial");
    }
}

void emit_process(emitter &ctx, std::string &out, const hb::ir::process &p)
{
    std::string lead = ctx.lead(p.line, 1);
    lead += ctx.lead(p.clock_line, 1);
    std::string trail = ctx.trail(p.line);
    std::size_t start = out.size();
    if (p.kind != hb::ir::process_kind::FF) {
        emit_unclocked(ctx, out, p);
    } else {
        std::string_view edge = p.edge == hb::ir::clock_edge::POS ? "posedge" : "negedge";
        std::string events = std::format("{} {}", edge, ctx.ref(p.clock));
        for (const hb::ir::async_control &reset : p.resets) {
            events += reset.edge == hb::ir::clock_edge::POS ? " or posedge " : " or negedge ";
            events += ctx.ref(reset.signal);
        }
        out +=
            ctx.indent(1) + std::format("{} @({}) begin{}\n", ctx.verilog ? "always" : "always_ff",
                                        events, block_name(ctx, p.locals, p.body));
        emit_locals(ctx, out, p.locals, p.body, 2);
        emit_stmts(ctx, out, p.body, true, 2);
        out += ctx.indent(1) + "end\n\n";
    }
    attach(out, start, lead, trail);
}

} // namespace

std::string emit_region(emitter &ctx, const hb::ir::region &r)
{
    std::string out = emit_signals(ctx, r);
    // Declared by the outermost block that needs it: a net in a branch not taken would be unused.
    bool declares_once =
        !ctx.is_once_declared && std::ranges::any_of(r.processes, [&](const hb::ir::process &p) {
            return waits_on_once(ctx, p);
        });
    if (declares_once) {
        out += ctx.indent(1) + "wire hb_once = 1'b0; // for blocks that read no signal\n\n";
        ctx.is_once_declared = true;
    }
    for (const hb::ir::process &p : r.processes) {
        emit_process(ctx, out, p);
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
        out += emit_elaboration_check(ctx, emit_expr(ctx, *check), name,
                                      "a resize here would truncate a signed value");
    }
    if (declares_once) {
        ctx.is_once_declared = false;
    }
    return out;
}

namespace
{

} // namespace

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
    std::string returns = emit_decl(ctx, f.return_type, "", net_role::PARAM);
    std::string out = ctx.indent(1) + "function automatic " + returns +
                      (returns.empty() ? "" : " ") + ctx.resolve(f.name) + "(";
    if (f.narrows) {
        out = ctx.indent(1) + "// verilator lint_off UNUSEDSIGNAL\n" + out;
    }
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        out += "input " + emit_decl(ctx, f.params[i].kind, f.params[i].name, net_role::PARAM);
        out += (i + 1 < f.params.size()) ? ", " : "";
    }
    out += ");\n";
    for (const hb::ir::signal &local : f.locals) {
        out += ctx.indent(2) + emit_decl(ctx, local.kind, local.name, net_role::LOCAL) +
               string_pre_size_initializer(local.kind) + ";\n";
    }
    if (ctx.verilog) {
        emit_loop_variables(ctx, out, f.body, 2);
        out += ctx.indent(2) + "begin\n"; // a Verilog function holds one statement
        emit_stmts(ctx, out, f.body, /*sequential=*/false, 3);
        out += ctx.indent(2) + "end\n";
    } else {
        emit_stmts(ctx, out, f.body, /*sequential=*/false, 2);
    }
    out += ctx.indent(1) + "endfunction\n";
    if (f.narrows) {
        out += ctx.indent(1) + "// verilator lint_on UNUSEDSIGNAL\n";
    }
    ctx.declared = std::move(module_names);
    ctx.comments = comments;
    return out;
}

namespace
{

} // namespace

} // namespace hb::emit
