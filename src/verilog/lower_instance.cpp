// lower_instance.cpp - module instances: parameter and port connections.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

namespace hb::verilog
{

namespace
{

// The child's parameters that an instance may set, in order.
std::vector<const parameter *> public_parameters(const module_decl &m)
{
    std::vector<const parameter *> out;
    for (const item &it : m.items) {
        if (it.kind == item_kind::PARAMETER && !it.param->is_local) {
            out.push_back(it.param);
        }
    }
    return out;
}

// The width of a parameter too wide to be worked with as a number; else 0.
long long wide_parameter(const parameter &p)
{
    auto plain = [](const expr *e) -> long long {
        if (!e || e->kind != expr_kind::NUMBER || e->bits.size() > 62) {
            return -1;
        }
        long long value = 0;
        for (char bit : e->bits) {
            value = value * 2 + (bit == '1' ? 1 : 0);
        }
        return value;
    };
    long long high = plain(p.packed.msb);
    long long low = plain(p.packed.lsb);
    return high >= 0 && low >= 0 && high - low + 1 > 63 ? high - low + 1 : 0;
}

// Each connection matched to a name, by name or by position; false after reporting a bad one.
template <typename Error>
bool match_connections(std::span<const connection> connections,
                       const std::vector<std::string_view> &names,
                       std::map<std::string_view, const connection *> &out, const Error &error)
{
    for (std::size_t i = 0; i < connections.size(); ++i) {
        const connection &c = connections[i];
        std::string_view name = c.name;
        if (name.empty()) {
            if (i >= names.size()) {
                error(c.loc, "there are more connections than the module takes");
                return false;
            }
            name = names[i];
        } else if (std::find(names.begin(), names.end(), name) == names.end()) {
            error(c.loc, std::format("the module has nothing named '{}' to connect", name));
            return false;
        }
        if (!out.emplace(name, &c).second) {
            error(c.loc, std::format("'{}' is connected twice", name));
            return false;
        }
    }
    return true;
}

} // namespace

// What this module's parameters and signals are with 'values' set, ending at parameter 'last'.
void lowerer::declare_as_child(const std::map<std::string_view, amount> &values,
                               const parameter *last)
{
    collect_routines(module_.items);
    for (const item &it : module_.items) {
        if (it.kind == item_kind::PARAMETER) {
            // Left alone, a public parameter has its default here, not an unknown value.
            auto found = values.find(it.param->name);
            bool is_needed = !it.param->is_local && wide_parameter(*it.param) == 0;
            if (is_needed && it.param->packed.msb) {
                amount width =
                    add(subtract(evaluate(*it.param->packed.msb), evaluate(*it.param->packed.lsb)),
                        constant_amount(1));
                is_needed = width.is_constant() && width.value <= 63;
            }
            amount value = is_needed ? evaluate(*it.param->value) : constant_amount(0);
            if (found != values.end()) {
                value = found->second;
            }
            declare_parameter(*it.param, it.param->is_local ? nullptr : &value);
            if (it.param == last) {
                return;
            }
        } else if (it.kind == item_kind::DECL) {
            declare_signal(*it.declaration);
        }
    }
}

// The width of the child's parameter 'p', whose range may name the parameters set before it;
// none for one that is an integer.
std::optional<amount>
lowerer::child_parameter_width(const module_decl &child,
                               const std::map<std::string_view, amount> &values, const parameter &p)
{
    lowerer inner(arena_, diagnostics_, modules_, child, options_);
    inner.declare_as_child(values, &p);
    const symbol *s = inner.find(p.name);
    if (!s || s->is_integer) {
        return std::nullopt;
    }
    return s->width;
}

// The child's port widths, in this module's terms: its parameters as this instance sets them.
bool lowerer::child_ports(const module_decl &child,
                          const std::map<std::string_view, amount> &values,
                          std::map<std::string_view, port_shape> &out)
{
    lowerer inner(arena_, diagnostics_, modules_, child, options_);
    inner.declare_as_child(values, nullptr);
    for (std::string_view name : child.port_order) {
        const symbol *s = inner.find(name);
        if (!s || s->dir == direction::NONE) {
            return false; // the child's own lowering reports it
        }
        for (const auto &[term, factor] : s->width.terms) {
            if (!find(term) && !atoms_.contains(term)) {
                return fixed_child_ports(child, values, out);
            }
        }
        out[name] = {s->width, s->is_signed, s->dir};
    }
    return true;
}

// A width this module can't express: it is worked out for the values the parameters have by
// default, and elaboration checks that they still have them.
bool lowerer::fixed_child_ports(const module_decl &child,
                                const std::map<std::string_view, amount> &values,
                                std::map<std::string_view, port_shape> &out)
{
    std::map<std::string_view, amount> fixed;
    bool is_already_fixed = true;
    for (const auto &[name, value] : values) {
        fixed[name] = constant_amount(value.value);
        if (!value.is_constant()) {
            is_already_fixed = false;
            require(hb::ir::binary_op::EQ, value, fixed[name]);
        }
    }
    if (is_already_fixed) {
        error(child.loc, std::format("a port of '{}' has a width that depends on a parameter in "
                                     "a way instances can't follow yet",
                                     child.name));
        return false;
    }
    out.clear();
    return child_ports(child, fixed, out);
}

bool lowerer::lower_generics(const item &it, const module_decl &child,
                             std::vector<hb::ir::connection> &out,
                             std::map<std::string_view, amount> &values)
{
    std::vector<const parameter *> parameters = public_parameters(child);
    std::vector<std::string_view> names;
    names.reserve(parameters.size());
    for (const parameter *p : parameters) {
        names.push_back(p->name);
    }
    std::map<std::string_view, const connection *> set;
    auto report = [this](location loc, std::string message) { error(loc, std::move(message)); };
    if (!match_connections(it.inst->parameters, names, set, report)) {
        return false;
    }
    for (const parameter *p : parameters) {
        auto found = set.find(p->name);
        if (found == set.end() || !found->second->value) {
            continue;
        }
        const expr &value = *found->second->value;
        if (!is_constant_expression(value)) {
            error(value.loc, "a parameter can only be set to a constant");
            return false;
        }
        if (long long width = wide_parameter(*p); width != 0) { // no number, so only passed on
            out.push_back({p->name, assigned_value(value, constant_amount(width))});
            continue;
        }
        if (value.kind == expr_kind::CONCAT || value.kind == expr_kind::REPLICATE) {
            expression_type type = self_type(value);
            if (!type.width.is_constant() || type.width.value > 63) {
                out.push_back({p->name, assigned_value(value, type.width)});
                continue;
            }
        }
        values[p->name] = evaluate(value);
        hb::ir::expr *actual = nullptr;
        // VHDL's actual has the formal's type: its width, whatever the value's own is.
        std::optional<amount> typed;
        if (!options_.keeps_verilog) {
            typed = child_parameter_width(child, values, *p);
        } else if (p->packed.msb && p->packed.msb->kind == expr_kind::NUMBER) {
            typed = add(subtract(evaluate(*p->packed.msb), evaluate(*p->packed.lsb)),
                        constant_amount(1));
        }
        if (typed) {
            actual = assigned_value(value, *typed);
        } else if (options_.keeps_verilog && p->packed.msb && value.kind == expr_kind::NUMBER) {
            // Its own size says it all: a decimal integer would be cut at 32 bits.
            actual = assigned_value(value, self_type(value).width);
        } else {
            actual = values[p->name].is_constant() ? integer_constant(values[p->name].value)
                                                   : integer_tree(value);
        }
        out.push_back({p->name, actual});
    }
    return true;
}

bool lowerer::is_whole_net(const expr &value, const port_shape &port)
{
    declare_implicit(value);
    const symbol *s = value.kind == expr_kind::NAME ? find(value.text) : nullptr;
    return s && s->kind == symbol_kind::NET && !s->is_memory && s->width.is_same(port.width);
}

// An input takes a signal of the port's own width; anything else goes through one.
hb::ir::expr *lowerer::connect_input(const expr &value, const port_shape &port,
                                     std::string_view signal_name, location loc)
{
    declare_implicit(value);
    hb::ir::expr *actual = assigned_value(value, port.width);
    if (actual->kind == hb::ir::expr_kind::NAME) {
        return actual;
    }
    std::string_view name = unique_name(signal_name);
    add_signal(name, {port.width, port.is_signed}, loc);
    hb::ir::concurrent_assign drive;
    drive.target = name;
    drive.value = actual;
    drive.line = line_of(loc);
    region_->assigns.push_back(drive);
    hb::ir::expr *result = node(hb::ir::expr_kind::NAME, port.width, port.is_signed);
    result->text = name;
    return result;
}

hb::ir::expr *lowerer::connect_output(const expr &value, const port_shape &port,
                                      std::string_view signal_name, location loc)
{
    declare_implicit(value);
    std::vector<const expr *> parts;
    if (value.kind == expr_kind::CONCAT) {
        parts.assign(value.args.begin(), value.args.end());
    } else {
        parts.push_back(&value);
    }
    std::vector<target> targets;
    amount total = constant_amount(0);
    for (const expr *part : parts) {
        target to;
        if (!lower_target(*part, to)) {
            return nullptr;
        }
        total = add(total, to.width);
        targets.push_back(to);
    }
    if (targets.size() == 1 && !targets.front().select && total.is_same(port.width)) {
        hb::ir::expr *whole = node(hb::ir::expr_kind::NAME, total, port.is_signed);
        whole->text = targets.front().signal->name;
        region_->instance_outputs.push_back(whole->text);
        return whole;
    }
    std::string_view name = unique_name(signal_name);
    add_signal(name, {port.width, port.is_signed}, loc);
    hb::ir::expr *result = node(hb::ir::expr_kind::NAME, port.width, port.is_signed);
    result->text = name;
    hb::ir::expr *value_of = total.value > port.width.value ? coerce(result, total, port.is_signed)
                                                            : truncate(result, total);
    assign_targets(targets, value_of, total, loc);
    return result;
}

void lowerer::lower_instance(const item &it)
{
    const instance &inst = *it.inst;
    auto found = modules_.find(inst.module_name);
    if (found == modules_.end()) {
        error(it.loc, std::format("no module named '{}' is among the inputs", inst.module_name));
        return;
    }
    const module_decl &child = *found->second;
    std::vector<hb::ir::connection> generics;
    std::map<std::string_view, amount> values;
    std::map<std::string_view, port_shape> shapes;
    if (!lower_generics(it, child, generics, values) || !child_ports(child, values, shapes)) {
        return;
    }
    std::vector<std::string_view> names(child.port_order.begin(), child.port_order.end());
    std::map<std::string_view, const connection *> set;
    auto report = [this](location loc, std::string message) { error(loc, std::move(message)); };
    if (!match_connections(inst.ports, names, set, report)) {
        return;
    }
    std::vector<hb::ir::connection> ports;
    for (std::string_view name : names) {
        const port_shape &port = shapes[name];
        auto connected = set.find(name);
        const expr *value = connected == set.end() ? nullptr : connected->second->value;
        std::string signal = std::format("{}_{}", inst.name, name);
        hb::ir::expr *actual = nullptr;
        if (value && port.dir == direction::INOUT && !is_whole_net(*value, port)) {
            error(it.loc, std::format("inout '{}' of '{}' must connect to a whole net of its width",
                                      name, inst.name));
        }
        if (value && port.dir == direction::INPUT) {
            actual = connect_input(*value, port, signal, it.loc);
        } else if (value) {
            actual = connect_output(*value, port, signal, it.loc);
        } else if (port.dir == direction::INPUT) {
            error(it.loc, std::format("input '{}' of '{}' is left unconnected", name, inst.name));
        }
        ports.push_back({name, actual});
        if (port.dir == direction::INOUT) {
            ports.back().dir = hb::ir::port_dir::INOUT; // SV output joins it to a net
        } else if (port.dir == direction::OUTPUT) {
            ports.back().dir = hb::ir::port_dir::OUTPUT;
        }
    }
    hb::ir::instance lowered;
    lowered.label = inst.name;
    lowered.module_name = child.name;
    lowered.generics = hb::common::make_array<hb::ir::connection>(arena_, generics);
    lowered.ports = hb::common::make_array<hb::ir::connection>(arena_, ports);
    lowered.line = line_of(it.loc);
    region_->instances.push_back(lowered);
}

} // namespace hb::verilog
