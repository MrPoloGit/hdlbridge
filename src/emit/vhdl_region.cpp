// vhdl_region.cpp - concurrent regions, generate statements and functions.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_writer.hpp"

#include <algorithm>
#include <format>

namespace hb::emit
{

// Every signal of the module, its generate blocks included, before any text is written.
void vhdl_writer::declare_signals(const hb::ir::region &r)
{
    for (const hb::ir::signal &s : r.signals) {
        names_.declare(s.name);
        signal_info info;
        info.kind = rep_of(s.kind);
        info.width = s.kind.width;
        info.low = s.kind.low;
        info.is_memory = s.kind.array_depth > 0;
        signals_[s.name] = info;
    }
    for (const hb::ir::instance &i : r.instances) {
        names_.declare(i.label);
    }
    for (const hb::ir::generate *g : r.generates) {
        names_.declare(g->label);
        if (!g->genvar.empty()) {
            names_.declare(g->genvar);
            signal_info info;
            info.kind = rep::SGN;
            info.width = 32;
            info.is_integer = true;
            signals_[g->genvar] = info;
        }
        for (const hb::ir::generate_arm &arm : g->arms) {
            declare_constants(arm.body);
            declare_signals(arm.body);
        }
    }
}

std::string vhdl_writer::region_text(const hb::ir::region &r, int level)
{
    std::string out;
    for (const hb::ir::concurrent_assign &a : r.assigns) {
        out += concurrent_text(a, level);
    }
    for (const hb::ir::process &p : r.processes) {
        out += (out.empty() ? "" : "\n") + process_text(p, level);
    }
    for (const hb::ir::instance &i : r.instances) {
        out += (out.empty() ? "" : "\n") + instance_text(i, level);
    }
    for (const hb::ir::generate *g : r.generates) {
        out += (out.empty() ? "" : "\n") + generate_text(*g, level);
    }
    return out;
}

// 'label : for i in .. generate' or 'label : if .. generate', each branch with its own
// declarations.
std::string vhdl_writer::generate_text(const hb::ir::generate &g, int level)
{
    // One statement has one label: arms the source named apart are each a statement of their own.
    bool has_own_labels =
        std::ranges::any_of(g.arms, [](const auto &arm) { return !arm.label.empty(); });
    if (g.genvar.empty() && (style_.vhdl93 || has_own_labels)) {
        return separate_generates(g, level);
    }
    std::string label = names_.ref(g.label);
    std::string out = lead(g.line, level);
    for (std::size_t i = 0; i < g.arms.size(); ++i) {
        const hb::ir::generate_arm &arm = g.arms[i];
        if (!g.genvar.empty()) {
            out += std::format("{}{} : for {} in {} {} {} generate\n", indent(level), label,
                               names_.ref(g.genvar), integer(*g.first),
                               g.ascending ? "to" : "downto", integer(*g.last));
        } else if (i == 0) {
            out += std::format("{}{} : if {} generate\n", indent(level), label,
                               integer_test(*arm.condition));
        } else if (arm.condition) {
            out +=
                std::format("{}elsif {} generate\n", indent(level), integer_test(*arm.condition));
        } else {
            out += indent(level) + "else generate\n";
        }
        // Sibling blocks may give one name to different types: each is read with its own.
        std::map<std::string_view, signal_info> outer = signals_;
        declare_constants(arm.body);
        declare_signals(arm.body);
        std::string declared = constant_declarations(arm.body.localparams, level + 1) +
                               signal_declarations(arm.body.signals, level + 1);
        std::string body = region_text(arm.body, level + 1);
        if (!declared.empty()) {
            std::string close;
            if (!style_.vhdl93) {
                close = indent(level);
                close += "end;\n";
            }
            out += declared;
            out += indent(level) + "begin\n";
            out += body;
            out += close;
        } else {
            out += body;
        }
        signals_ = std::move(outer);
    }
    return out + std::format("{}end generate;\n", indent(level));
}

const hb::ir::function *vhdl_writer::function_named(std::string_view name) const
{
    for (const hb::ir::function &f : module_.functions) {
        if (f.name == name) {
            return &f;
        }
    }
    return nullptr;
}

std::string vhdl_writer::call_text(const hb::ir::expr &e)
{
    const hb::ir::function &f = *function_named(e.text);
    std::string args;
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        args += (i == 0 ? "" : ", ") + value(*e.args[i], rep_of(f.params[i].kind));
    }
    return args.empty() ? names_.ref(f.name) : std::format("{}({})", names_.ref(f.name), args);
}

// Its parameters and variables shadow the module's signals while the body is written.
std::string vhdl_writer::function_text(const hb::ir::function &f)
{
    std::map<std::string_view, signal_info> outer = signals_;
    auto declare = [this](std::string_view name, const hb::ir::type &type) {
        names_.declare(name);
        signal_info info;
        info.kind = rep_of(type);
        info.width = type.width;
        info.low = type.low;
        info.is_variable = true;
        signals_[name] = info;
    };
    std::string params;
    // A signal passed in would hide itself under its own name, so inside it goes by another.
    std::vector<std::pair<std::string_view, std::string>> renamed;
    for (const hb::ir::param &p : f.params) {
        declare(p.name, p.kind);
        if (p.is_signal_read) {
            renamed.emplace_back(p.name, names_.ref(p.name));
            names_.redirect(p.name, names_.fresh(std::format("{}_now", p.name)));
        }
        params += std::format("{}{} : {}", params.empty() ? "" : "; ", names_.ref(p.name),
                              signal_type_text(p.kind));
    }
    returned_ = rep_of(f.return_type);
    std::string out = std::format("{}function {}{} return {} is\n", indent(1), names_.ref(f.name),
                                  params.empty() ? "" : "(" + params + ")", type_name(returned_));
    for (const hb::ir::signal &local : f.locals) {
        declare(local.name, local.kind);
        out += std::format("{}variable {} : {};\n", indent(2), names_.ref(local.name),
                           signal_type_text(local.kind));
    }
    out += indent(1) + "begin\n" + statements(f.body, 2) + indent(1) + "end function;\n";
    for (const auto &[name, own] : renamed) {
        names_.redirect(name, own);
    }
    signals_ = std::move(outer);
    return out;
}

} // namespace hb::emit
