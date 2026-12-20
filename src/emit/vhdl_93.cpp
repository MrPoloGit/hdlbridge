// vhdl_93.cpp - what '--std 93' writes for VHDL-2008's shorter forms, and the signals that
// stand in for 'out' ports.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_writer.hpp"

#include <format>

namespace hb::emit
{

namespace
{

using name_set = std::set<std::string_view>;

void reads_of(const hb::ir::expr *e, name_set &out)
{
    if (!e) {
        return;
    }
    if (e->kind == hb::ir::expr_kind::NAME) {
        out.insert(e->text);
        return;
    }
    for (const hb::ir::expr *child : {e->a, e->b, e->c, e->slice_hi_expr, e->slice_lo_expr}) {
        reads_of(child, out);
    }
    for (const hb::ir::expr *child : e->args) {
        reads_of(child, out);
    }
}

// The indexes and bounds of a target are read; the name it selects from is not.
void reads_of_target(const hb::ir::expr *target, name_set &out)
{
    for (const hb::ir::expr *at = target; at && at->kind != hb::ir::expr_kind::NAME; at = at->a) {
        for (const hb::ir::expr *child : {at->b, at->slice_hi_expr, at->slice_lo_expr}) {
            reads_of(child, out);
        }
    }
}

void reads_of(std::span<hb::ir::stmt *const> body, name_set &out)
{
    for (const hb::ir::stmt *s : body) {
        reads_of(s->value, out);
        reads_of(s->selector, out);
        reads_of_target(s->target_expr, out);
        for (const hb::ir::expr *arg : s->call_args) {
            reads_of(arg, out);
        }
        for (const hb::ir::if_branch &branch : s->branches) {
            reads_of(branch.condition, out);
            reads_of(branch.body, out);
        }
        for (const hb::ir::case_choice &choice : s->cases) {
            reads_of(choice.body, out);
        }
        reads_of(s->body, out);
    }
}

// Everything read anywhere in a region. An instance reads what its inputs are connected to.
void reads_of(const hb::ir::region &r, const ir_modules &modules, name_set &out)
{
    for (const hb::ir::concurrent_assign &a : r.assigns) {
        reads_of(a.value, out);
        reads_of_target(a.target_expr, out);
    }
    for (const hb::ir::process &p : r.processes) {
        reads_of(p.body, out);
        if (!p.clock.empty()) {
            out.insert(p.clock);
        }
        for (const hb::ir::async_control &reset : p.resets) {
            out.insert(reset.signal);
        }
    }
    for (const hb::ir::instance &i : r.instances) {
        const hb::ir::module &child = *modules.at(i.module_name);
        for (std::size_t n = 0; n < i.ports.size(); ++n) {
            if (child.ports[n].dir == hb::ir::port_dir::INPUT) {
                reads_of(i.ports[n].actual, out);
            }
        }
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            reads_of(arm.body, modules, out);
        }
    }
}

void names_of_signals(const hb::ir::region &r, name_set &out)
{
    for (const hb::ir::signal &s : r.signals) {
        out.insert(s.name);
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            names_of_signals(arm.body, out);
        }
    }
}

// The names of which some assignment writes only a part: a bit, a slice or an element.
void part_writes(std::span<hb::ir::stmt *const> body, name_set &out)
{
    for (const hb::ir::stmt *s : body) {
        bool is_part = s->index || !s->field.empty() ||
                       (s->target_expr && s->target_expr->kind != hb::ir::expr_kind::NAME);
        if (s->kind == hb::ir::stmt_kind::ASSIGN && is_part) {
            out.insert(s->target);
        }
        for (const hb::ir::if_branch &branch : s->branches) {
            part_writes(branch.body, out);
        }
        for (const hb::ir::case_choice &choice : s->cases) {
            part_writes(choice.body, out);
        }
        part_writes(s->body, out);
        for (std::size_t i = 0; s->called && i < s->call_args.size(); ++i) {
            const hb::ir::expr *at = s->call_args[i];
            if (s->called->params[i].dir == hb::ir::port_dir::INPUT ||
                at->kind == hb::ir::expr_kind::NAME) {
                continue;
            }
            while (at->a && at->kind != hb::ir::expr_kind::NAME) {
                at = at->a;
            }
            out.insert(at->text);
        }
    }
}

void part_writes(const hb::ir::region &r, name_set &out)
{
    for (const hb::ir::concurrent_assign &a : r.assigns) {
        if (a.index || !a.field.empty() ||
            (a.target_expr && a.target_expr->kind != hb::ir::expr_kind::NAME)) {
            out.insert(a.target);
        }
    }
    for (const hb::ir::process &p : r.processes) {
        part_writes(p.body, out);
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            part_writes(arm.body, out);
        }
    }
}

} // namespace

// What 'process (all)' would be sensitive to; "" when the process reads no signal.
std::string vhdl_writer::sensitivity_list(const hb::ir::process &p)
{
    name_set signals;
    names_of_signals(module_, signals);
    for (const hb::ir::port &port : module_.ports) {
        signals.insert(port.name);
    }
    name_set read;
    reads_of(p.body, read);
    for (const hb::ir::procedure *made : p.procedures) {
        reads_of(made->body, read);
    }
    std::string out;
    for (std::string_view name : read) {
        if (signals.contains(name)) {
            out += (out.empty() ? "" : ", ") + names_.ref(name);
        }
    }
    return out;
}

// 'out' ports that need a signal to drive them: those read, which VHDL-93 can't do, and those
// with a starting value written by part, which GHDL loses where a port map converts the type.
std::vector<const hb::ir::port *> vhdl_writer::stood_in_outputs() const
{
    name_set read;
    if (style_.vhdl93) {
        reads_of(module_, modules_, read);
    }
    name_set parts;
    part_writes(module_, parts);
    std::vector<const hb::ir::port *> out;
    for (const hb::ir::port &p : module_.ports) {
        bool is_needed = read.contains(p.name) || (p.init && parts.contains(p.name));
        if (p.dir == hb::ir::port_dir::OUTPUT && is_needed) {
            out.push_back(&p);
        }
    }
    return out;
}

// The signals' declarations are added to 'declared', their drivers returned.
std::string vhdl_writer::redirect_outputs(std::span<const hb::ir::port *const> ports,
                                          std::string &declared)
{
    std::string drivers;
    for (const hb::ir::port *stood_in : ports) {
        const hb::ir::port &p = *stood_in;
        std::string port = names_.ref(p.name);
        std::string signal = names_.fresh(std::format("{}_i", p.name));
        names_.redirect(p.name, signal);
        std::string init = p.init ? " := " + value(*p.init, rep_of(p.kind)) : std::string{};
        declared +=
            std::format("{}signal {} : {}{};\n", indent(1), signal, signal_type_text(p.kind), init);
        drivers += std::format("{}{} <= {};\n", indent(1), port, signal);
    }
    return drivers;
}

// A 'case' selector needs a subtype fixed at analysis, which only a qualification gives.
std::string vhdl_writer::qualified_selector(const hb::ir::expr &selector, rep kind)
{
    std::string text = value(selector, kind);
    if (kind == rep::BIT) {
        return text;
    }
    std::string_view word = "sgn";
    if (kind == rep::VEC) {
        word = "slv";
    } else if (kind == rep::UNS) {
        word = "uns";
    }
    std::string name = names_.ref(std::format("hb_{}{}", word, selector.width));
    helpers_.insert(
        std::format("subtype:{} is {}({} downto 0)", name, type_name(kind), selector.width - 1));
    return std::format("{}'({})", name, text);
}

// 'x <= a when c else b' is only concurrent before 2008: in a process it is an 'if'.
std::string vhdl_writer::conditional_assignment(const std::string &head, const hb::ir::expr &v,
                                                rep kind, int level)
{
    if (v.kind != hb::ir::expr_kind::COND) {
        return std::format("{}{}{};\n", indent(level), head, assigned_text(v, kind));
    }
    std::string out = std::format("{}if {} then\n", indent(level), condition(*v.a));
    out += conditional_assignment(head, *v.b, kind, level + 1);
    out += indent(level) + "else\n";
    out += conditional_assignment(head, *v.c, kind, level + 1);
    return out + indent(level) + "end if;\n";
}

// Without 'elsif' and 'else generate', every branch is a generate of its own, whose condition
// rules out the ones before it.
std::string vhdl_writer::separate_generates(const hb::ir::generate &g, int level)
{
    std::string out = lead(g.line, level);
    std::string earlier;
    for (std::size_t i = 0; i < g.arms.size(); ++i) {
        const hb::ir::generate_arm &arm = g.arms[i];
        std::string own = arm.condition ? integer_test(*arm.condition) : std::string{};
        std::string test = earlier;
        if (!own.empty()) {
            test += (test.empty() ? "" : " and ") + (test.empty() ? own : "(" + own + ")");
            earlier += (earlier.empty() ? "" : " and ") + std::format("not ({})", own);
        }
        std::string label;
        if (!arm.label.empty()) {
            label = names_.ref(arm.label);
        } else {
            label = i == 0 ? names_.ref(g.label) : names_.fresh(std::string(g.label));
        }
        out += std::format("{}{} : if {} generate\n", indent(level), label, test);
        std::map<std::string_view, signal_info> outer = signals_; // as in generate_text
        declare_constants(arm.body);
        declare_signals(arm.body);
        std::string declared = constant_declarations(arm.body.localparams, level + 1) +
                               signal_declarations(arm.body.signals, level + 1);
        std::string body = region_text(arm.body, level + 1);
        if (declared.empty()) {
            out += body;
        } else {
            out += declared;
            out += indent(level);
            out += "begin\n";
            out += body;
        }
        out += indent(level) + "end generate;\n";
        signals_ = std::move(outer);
    }
    return out;
}

} // namespace hb::emit
