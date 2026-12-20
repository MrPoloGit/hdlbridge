// sv_emitter.cpp - renders an IR module as SystemVerilog or Verilog text.
// SPDX-License-Identifier: Apache-2.0
#include "emit/sv_internal.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "common/version.hpp"

namespace hb::emit
{

// A practical subset of SystemVerilog/Verilog keywords that VHDL signal, port or variable names are
// likely to collide with. Not the full grammar; extend it when a real design hits a gap
// (docs/PLAN.md section 7).
bool is_reserved_word(std::string_view name)
{
    static const std::unordered_set<std::string_view> keywords = {
        "module",
        "endmodule",
        "input",
        "output",
        "inout",
        "logic",
        "wire",
        "reg",
        "tri",
        "always",
        "always_ff",
        "always_comb",
        "always_latch",
        "initial",
        "final",
        "begin",
        "end",
        "if",
        "else",
        "case",
        "casex",
        "casez",
        "endcase",
        "default",
        "for",
        "while",
        "do",
        "repeat",
        "forever",
        "break",
        "continue",
        "return",
        "function",
        "endfunction",
        "task",
        "endtask",
        "automatic",
        "static",
        "const",
        "var",
        "parameter",
        "localparam",
        "specparam",
        "genvar",
        "generate",
        "endgenerate",
        "assign",
        "deassign",
        "posedge",
        "negedge",
        "edge",
        "package",
        "endpackage",
        "import",
        "export",
        "program",
        "endprogram",
        "interface",
        "endinterface",
        "modport",
        "class",
        "endclass",
        "extends",
        "virtual",
        "struct",
        "union",
        "packed",
        "enum",
        "typedef",
        "type",
        "signed",
        "unsigned",
        "bit",
        "byte",
        "shortint",
        "int",
        "longint",
        "integer",
        "real",
        "realtime",
        "shortreal",
        "time",
        "void",
        "string",
        "event",
        "chandle",
        "primitive",
        "endprimitive",
        "table",
        "endtable",
        "fork",
        "join",
        "join_any",
        "join_none",
        "disable",
        "wait",
        "force",
        "release",
        "rand",
        "randc",
        "constraint",
        "randomize",
        "property",
        "endproperty",
        "sequence",
        "endsequence",
        "assert",
        "assume",
        "cover",
        "bind",
        "defparam",
        "unique",
        "priority",
        "new",
        "null",
        "this",
        "super",
        "local",
        "extern",
        "pure",
        "context",
        "alias",
        "let",
        "and",
        "or",
        "not",
        "nand",
        "nor",
        "xor",
        "xnor",
        "buf",
        "inside",
        "with",
        "soft",
        "dist",
        "accept_on",
        "before",
        "bins",
        "binsof",
        "checker",
        "clocking",
        "covergroup",
        "coverpoint",
        "cross",
        "endchecker",
        "endclocking",
        "endgroup",
        "eventually",
        "expect",
        "first_match",
        "foreach",
        "forkjoin",
        "global",
        "iff",
        "ignore_bins",
        "illegal_bins",
        "implements",
        "implies",
        "interconnect",
        "intersect",
        "matches",
        "nettype",
        "nexttime",
        "protected",
        "randcase",
        "randsequence",
        "ref",
        "reject_on",
        "restrict",
        "s_always",
        "s_eventually",
        "s_nexttime",
        "s_until",
        "s_until_with",
        "solve",
        "strong",
        "sync_accept_on",
        "sync_reject_on",
        "tagged",
        "throughout",
        "timeprecision",
        "timeunit",
        "unique0",
        "until",
        "until_with",
        "untyped",
        "uwire",
        "wait_order",
        "weak",
        "wildcard",
        "within",
    };
    return keywords.contains(name);
}

// A comment opening with a tool's name would be read as an instruction to it.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the text, then its mark
std::string comment_text(std::string_view text, std::string_view mark)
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
            return "// (" + std::string(mark) + ") " + std::string(rest);
        }
    }
    return "//" + std::string(text);
}

namespace
{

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

// Every name some process assigns: those, and no others, are 'reg' in Verilog.
void collect_assigned(const emitter &ctx, const hb::ir::region &r,
                      std::unordered_set<std::string> &out)
{
    for (const hb::ir::signal &s : r.signals) {
        if (!s.init_values.empty()) {
            out.insert(ctx.key(s.name)); // an 'initial' block sets it
        }
    }
    for (const hb::ir::process &p : r.processes) {
        hb::ir::for_each_stmt(p.body, [&](const hb::ir::stmt &s) {
            if (s.kind != hb::ir::stmt_kind::ASSIGN) {
                return;
            }
            const hb::ir::expr *root = s.target_expr;
            while (root && root->kind != hb::ir::expr_kind::NAME && root->a) {
                root = root->a;
            }
            out.insert(ctx.key(root ? root->text : s.target));
        });
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            collect_assigned(ctx, arm.body, out);
        }
    }
}

// The signals and ports joined to an instance's 'inout': SV allows no variable there.
void collect_nets(const emitter &ctx, const hb::ir::region &r, std::unordered_set<std::string> &out)
{
    for (const hb::ir::instance &inst : r.instances) {
        for (const hb::ir::connection &c : inst.ports) {
            const hb::ir::expr *root = c.actual;
            while (root && root->kind != hb::ir::expr_kind::NAME && root->a) {
                root = root->a;
            }
            if (c.dir == hb::ir::port_dir::INOUT && root) {
                out.insert(ctx.key(root->text));
            }
        }
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            collect_nets(ctx, arm.body, out);
        }
    }
}

// The module line with its ports, or without the parentheses when it has none.
std::string emit_port_list(emitter &ctx, const hb::ir::module &m, const std::string &generic_header)
{
    if (m.ports.empty()) {
        return std::format("module {}{};\n", ctx.resolve(m.name), generic_header);
    }
    std::string out = std::format("module {}{} (\n", ctx.resolve(m.name), generic_header);
    for (std::size_t i = 0; i < m.ports.size(); ++i) {
        out += ctx.lead(m.ports[i].line, 1);
        out += ctx.indent(1) + emit_port(ctx, m.ports[i]);
        out += (i + 1 < m.ports.size()) ? "," : "";
        if (i + 1 == m.ports.size() || m.ports[i + 1].line != m.ports[i].line) {
            out += ctx.trail(m.ports[i].line);
        }
        out += "\n";
    }
    return out + ");\n";
}

std::string emit_module(emitter &ctx, const hb::ir::module &m, std::string_view source_file)
{
    ctx.is_case_sensitive = m.is_case_sensitive;
    for (const auto &g : m.generics) {
        ctx.declare(g.name);
        ctx.constants.insert(ctx.key(g.name));
    }
    for (const auto &p : m.localparams) {
        ctx.constants.insert(ctx.key(p.name));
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

    std::string out = std::format("// Generated by hdlbridge {} from {}. Do not edit by hand.\n",
                                  hb::common::VERSION, source_file);

    if (ctx.comments && !ctx.comments->code.empty()) {
        out += ctx.lead(*ctx.comments->code.begin(), 0); // the file's own header
    }
    out += ctx.lead(m.line, 0);
    std::string module_trail = ctx.trail(m.line);
    std::string generic_header;
    for (std::string_view package : m.imports) {
        generic_header += std::format(" import {}::*;", ctx.resolve(package));
    }
    generic_header += emit_generic_header(ctx, m.generics);
    std::size_t header = out.size();
    out += emit_port_list(ctx, m, generic_header);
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
            out += ctx.indent(1) + std::format("localparam {} = {};\n",
                                               emit_decl(ctx, p.kind, p.name, net_role::PARAM),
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
        out += emit_elaboration_check(ctx, checks[i], std::format("hb_check_{}", i),
                                      "converted for other generic values than these");
    }
    if (!m.elaboration_checks.empty()) {
        out += "\n";
    }

    out += emit_region(ctx, m);
    if (ctx.verilog) {
        for (const hb::ir::port &p : m.ports) {
            if (p.init) {
                out += ctx.indent(1) +
                       std::format("initial {} = {};\n", ctx.ref(p.name), emit_expr(ctx, *p.init));
            }
        }
    }
    out += "endmodule\n";
    return with_line_endings(ctx, std::move(out));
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
    return emit_module(ctx, m, source_file);
}

verilog_result emit_upgraded(const hb::ir::module &m, std::string_view source_file,
                             std::vector<name_mapping> *name_map, const style_options &style,
                             const hb::common::comment_table *comments)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;
    ctx.comments = comments;
    ctx.rewritten = true;
    ctx.is_case_sensitive = m.is_case_sensitive;
    collect_nets(ctx, m, ctx.nets);
    std::string text = emit_module(ctx, m, source_file);
    return {std::move(text), std::move(ctx.errors)};
}

verilog_result emit_verilog(const hb::ir::module &m, std::string_view source_file,
                            std::vector<name_mapping> *name_map, const style_options &style,
                            const hb::common::comment_table *comments)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;
    ctx.comments = comments;
    ctx.verilog = true;
    ctx.is_case_sensitive = m.is_case_sensitive;
    collect_assigned(ctx, m, ctx.regs);
    // What starts at a value is set by an 'initial' block, so it must be a 'reg'.
    for (const hb::ir::signal &s : m.signals) {
        if (!s.init_values.empty()) {
            ctx.regs.insert(ctx.key(s.name));
        }
    }
    for (const hb::ir::port &p : m.ports) {
        if (p.init) {
            ctx.regs.insert(ctx.key(p.name));
        }
    }
    if (!m.enum_types.empty() || !m.record_types.empty() || !m.imports.empty()) {
        ctx.fail("the module still has enumeration or record types or imports");
    }
    std::string text = emit_module(ctx, m, source_file);
    return {std::move(text), std::move(ctx.errors)};
}

std::string emit_type_package(const hb::ir::type_package &package, std::string_view source_file,
                              std::vector<name_mapping> *name_map, const style_options &style)
{
    emitter ctx;
    ctx.name_map = name_map;
    ctx.style = style;

    std::string out = std::format("// Generated by hdlbridge {} from {}. Do not edit by hand.\n",
                                  hb::common::VERSION, source_file);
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
