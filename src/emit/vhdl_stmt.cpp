// vhdl_stmt.cpp - assignments, processes and their statements.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_writer.hpp"

#include <format>
#include <optional>

namespace hb::emit
{

namespace
{

using hb::ir::expr;
using hb::ir::expr_kind;

// True if `e` is operators over literals alone, which have no type of their own.
bool is_all_literals(const expr &e)
{
    if (e.kind == expr_kind::UNARY) {
        return is_all_literals(*e.a);
    }
    if (e.kind == expr_kind::BINARY) {
        return is_all_literals(*e.a) && is_all_literals(*e.b);
    }
    return e.kind == expr_kind::BIT_VECTOR_CONST;
}

} // namespace

// The destination of an assignment, and the type its value must have.
std::string vhdl_writer::target_text(std::string_view name, const expr *select, rep &kind)
{
    auto found = signals_.find(name);
    kind = found == signals_.end() ? rep::VEC : found->second.kind;
    std::string text = names_.ref(name);
    if (!select) {
        return text;
    }
    std::vector<const expr *> chain;
    for (const expr *at = select; at && at->kind != expr_kind::NAME; at = at->a) {
        chain.push_back(at);
    }
    bool is_memory = found != signals_.end() && found->second.is_memory;
    for (std::size_t i = chain.size(); i-- > 0;) {
        const expr &part = *chain[i];
        text += select_suffix(part);
        bool is_word = is_memory && i + 1 == chain.size();
        if (!is_word && is_bit(part)) {
            kind = rep::BIT;
        }
    }
    return text;
}

// The right side of an assignment; '?:' becomes 'x when c else y'.
std::string vhdl_writer::assigned_text(const expr &value_expr, rep want)
{
    std::string text;
    const expr *at = &value_expr;
    while (at->kind == expr_kind::COND) {
        text += std::format("{} when {} else ", value(*at->b, want), condition(*at->a));
        at = at->c;
    }
    // Where the target gives the type, a concatenation needs no qualification.
    bool is_concat = at->kind == expr_kind::BINARY && at->bop == hb::ir::binary_op::CONCAT;
    std::string last = value(*at, want);
    std::string prefix = std::format("{}'(", type_name(want));
    if (is_concat && want != rep::BIT && last.starts_with(prefix) && text.empty()) {
        last = last.substr(prefix.size(), last.size() - prefix.size() - 1);
    }
    return text + last;
}

std::string vhdl_writer::concurrent_text(const hb::ir::concurrent_assign &a, int level)
{
    rep kind = rep::VEC;
    std::string target = target_text(a.target, a.target_expr, kind);
    return std::format("{}{}{} <= {};{}\n", lead(a.line, level), indent(level), target,
                       assigned_text(*a.value, kind), trail(a.line));
}

std::string vhdl_writer::statements(std::span<hb::ir::stmt *const> body, int level)
{
    std::string out;
    for (const hb::ir::stmt *s : body) {
        out += statement(*s, level);
    }
    return out.empty() ? indent(level) + "null;\n" : out;
}

std::string vhdl_writer::statement(const hb::ir::stmt &s, int level)
{
    if (s.kind == hb::ir::stmt_kind::IF_STMT) {
        return if_text(s, level);
    }
    if (s.kind == hb::ir::stmt_kind::CASE_STMT) {
        return case_text(s, level);
    }
    if (s.kind == hb::ir::stmt_kind::FOR_LOOP) {
        return loop_text(s, level);
    }
    if (s.kind == hb::ir::stmt_kind::WHILE_LOOP) {
        // The header first, so that it, not the body, takes this line's comments.
        std::string out = std::format("{}{}while {} loop{}\n", lead(s.line, level), indent(level),
                                      condition(*s.value), trail(s.line));
        out += statements(s.body, level + 1);
        return out + indent(level) + "end loop;\n";
    }
    if (s.kind == hb::ir::stmt_kind::PROCEDURE_CALL) {
        return call_statement(s, level);
    }
    if (s.kind == hb::ir::stmt_kind::RETURN_STMT) {
        return std::format("{}return {};\n", indent(level), value(*s.value, returned_));
    }
    rep kind = rep::VEC;
    if (s.target_expr && is_moving_slice(*s.target_expr)) {
        const expr &part = *s.target_expr;
        std::string target = target_text(s.target, part.a, kind);
        std::string width = part.indexed_width_expr ? integer(*part.indexed_width_expr)
                                                    : std::to_string(part.indexed_width);
        std::string bit = use_helper(std::format("hb_at:{}", type_name(kind)));
        return std::format("{0}{1}for hb_k in 0 to {2} - 1 loop{3}\n{4}{5}({6} + hb_k) {7} "
                           "{8}({9}, hb_k);\n{1}end loop;\n",
                           lead(s.line, level), indent(level), width, trail(s.line),
                           indent(level + 1), target, integer(*part.slice_lo_expr),
                           s.is_variable ? ":=" : "<=", bit, assigned_text(*s.value, kind));
    }
    std::string target = target_text(s.target, s.target_expr, kind);
    if (style_.vhdl93 && s.value->kind == expr_kind::COND) {
        std::string head = std::format("{} {} ", target, s.is_variable ? ":=" : "<=");
        return lead(s.line, level) + conditional_assignment(head, *s.value, kind, level);
    }
    return std::format("{}{}{} {} {};{}\n", lead(s.line, level), indent(level), target,
                       s.is_variable ? ":=" : "<=", assigned_text(*s.value, kind), trail(s.line));
}

std::string vhdl_writer::if_text(const hb::ir::stmt &s, int level)
{
    std::string out = lead(s.line, level);
    std::string_view word = "if";
    for (const hb::ir::if_branch &branch : s.branches) {
        if (branch.condition) {
            out += std::format("{}{} {} then{}\n", indent(level), word,
                               condition(*branch.condition), trail(branch.line));
        } else {
            out += std::format("{}else{}\n", indent(level), trail(branch.line));
        }
        out += statements(branch.body, level + 1);
        word = "elsif";
    }
    return out + indent(level) + "end if;\n";
}

std::string vhdl_writer::case_text(const hb::ir::stmt &s, int level)
{
    // Constants used as choices are std_logic_vector (or signed), and the selector follows.
    rep kind = is_bit(*s.selector) ? rep::BIT : rep::VEC;
    for (const hb::ir::case_choice &choice : s.cases) {
        for (const expr *v : choice.values) {
            if (v->kind == expr_kind::NAME) {
                kind = natural_rep(*v);
            }
        }
    }
    std::string_view matching = s.is_matching ? "?" : "";
    bool is_qualified = style_.vhdl93 || is_all_literals(*s.selector);
    std::string out =
        std::format("{}{}case{} {} is{}\n", lead(s.line, level), indent(level), matching,
                    is_qualified ? qualified_selector(*s.selector, kind) : value(*s.selector, kind),
                    trail(s.line));
    bool has_others = false;
    for (const hb::ir::case_choice &choice : s.cases) {
        std::string choices;
        for (const expr *v : choice.values) {
            choices += (choices.empty() ? "" : " | ") + value(*v, kind);
        }
        has_others = has_others || choice.is_others;
        out += std::format("{}{}when {} =>{}\n", lead(choice.line, level + 1), indent(level + 1),
                           choice.is_others ? "others" : choices, trail(choice.line));
        out += statements(choice.body, level + 2);
    }
    if (!has_others) {
        out += indent(level + 1) + "when others =>\n" + indent(level + 2) + "null;\n";
    }
    return out + indent(level) + std::format("end case{};\n", matching);
}

// The counter is VHDL's own loop parameter, an integer.
std::string vhdl_writer::loop_text(const hb::ir::stmt &s, int level)
{
    auto before = signals_.find(s.loop_var);
    std::optional<signal_info> outer;
    if (before != signals_.end()) {
        outer = before->second;
    }
    signal_info info;
    info.kind = rep::SGN;
    info.width = 32;
    info.is_integer = true;
    signals_[s.loop_var] = info;
    std::string first =
        s.loop_first_expr ? integer(*s.loop_first_expr) : std::to_string(s.loop_first);
    std::string last = s.loop_last_expr ? integer(*s.loop_last_expr) : std::to_string(s.loop_last);
    std::string out = std::format("{}{}for {} in {} {} {} loop{}\n", lead(s.line, level),
                                  indent(level), names_.ref(s.loop_var), first,
                                  s.loop_ascending ? "to" : "downto", last, trail(s.line));
    out += statements(s.body, level + 1);
    if (outer) {
        signals_[s.loop_var] = *outer;
    }
    return out + indent(level) + "end loop;\n";
}

void vhdl_writer::declare_variable(std::string_view name, const hb::ir::type &type)
{
    names_.declare(name);
    signal_info info;
    info.kind = rep_of(type);
    info.width = type.width;
    info.low = type.low;
    info.is_variable = true;
    signals_[name] = info;
}

std::string vhdl_writer::variable_text(const hb::ir::signal &local, int level)
{
    std::string out = std::format("{}variable {} : {}", indent(level), names_.ref(local.name),
                                  signal_type_text(local.kind));
    if (!local.init_values.empty()) {
        out += " := " + value(*local.init_values[0], rep_of(local.kind));
    }
    return out + ";\n";
}

// Its parameters and variables shadow the process's and the module's while it is written.
std::string vhdl_writer::procedure_text(const hb::ir::procedure &made, int level)
{
    std::map<std::string_view, signal_info> outer = signals_;
    std::string params;
    std::string before = "\n" + indent(level + 1);
    for (const hb::ir::param &p : made.params) {
        declare_variable(p.name, p.kind);
        std::string_view mode = "variable {} : inout {}";
        if (p.dir == hb::ir::port_dir::INPUT) {
            mode = "constant {} : in {}";
        } else if (p.dir == hb::ir::port_dir::OUTPUT) {
            mode = "variable {} : out {}";
        }
        std::string name = names_.ref(p.name);
        std::string type = signal_type_text(p.kind);
        params += (params.empty() ? "" : ";") + before;
        params += std::vformat(mode, std::make_format_args(name, type));
    }
    std::string out = std::format("{}procedure {}{} is\n", indent(level), names_.ref(made.name),
                                  params.empty() ? "" : " (" + params + "\n" + indent(level) + ")");
    for (const hb::ir::signal &local : made.locals) {
        declare_variable(local.name, local.kind);
        out += variable_text(local, level + 1);
    }
    out += indent(level) + "begin\n" + statements(made.body, level + 1);
    signals_ = std::move(outer);
    return out + indent(level) + "end procedure;\n";
}

std::string vhdl_writer::call_statement(const hb::ir::stmt &s, int level)
{
    std::string args;
    for (std::size_t i = 0; i < s.call_args.size(); ++i) {
        args += args.empty() ? "" : ", ";
        args += value(*s.call_args[i], rep_of(s.called->params[i].kind));
    }
    std::string call = names_.ref(s.target) + (args.empty() ? "" : "(" + args + ")");
    return std::format("{}{}{};{}\n", lead(s.line, level), indent(level), call, trail(s.line));
}

std::string vhdl_writer::process_text(const hb::ir::process &p, int level)
{
    for (const hb::ir::signal &local : p.locals) {
        declare_variable(local.name, local.kind);
    }
    for (const hb::ir::procedure *made : p.procedures) {
        names_.declare(made->name);
    }
    bool is_clocked = p.kind == hb::ir::process_kind::FF;
    std::string sensitivity = style_.vhdl93 && !is_clocked ? sensitivity_list(p) : "all";
    if (is_clocked) {
        sensitivity = names_.ref(p.clock);
        for (const hb::ir::async_control &reset : p.resets) {
            sensitivity += ", " + names_.ref(reset.signal);
        }
    }
    std::string out = lead(p.line, level);
    bool waits = sensitivity.empty(); // reads nothing: runs once
    out += waits ? indent(level) + "process is\n"
                 : std::format("{}process ({}) is\n", indent(level), sensitivity);
    for (const hb::ir::signal &local : p.locals) {
        out += variable_text(local, level + 1);
    }
    for (const hb::ir::procedure *made : p.procedures) {
        out += procedure_text(*made, level + 1);
    }
    out += indent(level) + "begin\n";
    if (!is_clocked) {
        out += statements(p.body, level + 1);
        out += waits ? indent(level + 1) + "wait;\n" : "";
        return out + indent(level) + "end process;\n";
    }
    const char *edge = p.edge == hb::ir::clock_edge::POS ? "rising_edge" : "falling_edge";
    std::string clock = names_.ref(p.clock);
    if (signals_[p.clock].kind != rep::BIT) {
        clock += std::format("({})", signals_[p.clock].low);
    }
    std::string clocked = std::format("{}({})", edge, clock);
    if (p.resets.empty()) {
        out += std::format("{}if {} then\n", indent(level + 1), clocked);
        out += statements(p.body, level + 2);
    } else {
        std::string_view word = "if";
        for (const hb::ir::if_branch &branch : p.body.front()->branches) {
            std::string test = branch.condition ? condition(*branch.condition) : clocked;
            out += std::format("{}{}{} {} then{}\n", lead(branch.line, level + 1),
                               indent(level + 1), word, test, trail(branch.line));
            out += statements(branch.body, level + 2);
            word = "elsif";
        }
    }
    out += indent(level + 1) + "end if;\n";
    return out + indent(level) + "end process;\n";
}

} // namespace hb::emit
