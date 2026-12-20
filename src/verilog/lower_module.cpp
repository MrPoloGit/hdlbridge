// lower_module.cpp - declarations and module items.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <utility>
#include <limits>

#include "common/case.hpp"

namespace hb::verilog
{

namespace
{

using hb::common::to_lower;

bool is_variable_kind(net_kind kind) { return kind == net_kind::REG || kind == net_kind::INTEGER; }

} // namespace

lowerer::lowerer(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                 const module_map &modules, const module_decl &module, const lower_options &options)
    : arena_(arena), diagnostics_(diagnostics), modules_(modules), module_(module),
      options_(options)
{
}

void lowerer::error(location loc, std::string message)
{
    diagnostics_.report(hb::common::severity::ERROR, {std::string(loc.file), loc.line, loc.column},
                        std::move(message));
}

void lowerer::warn(location loc, std::string message, std::string_view code)
{
    diagnostics_.report(hb::common::severity::WARNING,
                        {std::string(loc.file), loc.line, loc.column}, std::move(message), code);
}

// Comments are only known for the module's own file.
int lowerer::line_of(location loc) const { return loc.file == module_.loc.file ? loc.line : 0; }

symbol *lowerer::find(std::string_view name)
{
    auto found = symbols_.find(name);
    return found == symbols_.end() ? nullptr : &found->second;
}

symbol *lowerer::declare(std::string_view name, location loc, symbol_kind kind)
{
    if (symbols_.contains(name)) {
        error(loc, std::format("'{}' is declared more than once", name));
        return nullptr;
    }
    symbol &s = symbols_[name];
    s.name = name;
    s.loc = loc;
    s.kind = kind;
    declared_.push_back(name);
    taken_.insert(to_lower(name));
    return &s;
}

std::string_view lowerer::keep(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    char *copy = arena_.allocate_bytes(text.size(), 1);
    std::memcpy(copy, text.data(), text.size());
    return {copy, text.size()};
}

// VHDL ignores case, so a generated name must differ from every name in more than case.
std::string_view lowerer::unique_name(std::string_view base)
{
    std::string name(base);
    if (!taken_.insert(to_lower(name)).second) {
        // Names are never given back, so the search goes on where it last stopped.
        int &next = suffixes_.try_emplace(to_lower(base), 2).first->second;
        for (bool is_taken = true; is_taken;) {
            name = std::format("{}{}", base, next++);
            is_taken = !taken_.insert(to_lower(name)).second;
        }
    }
    return keep(name);
}

bool override_parameter(const module_decl &module, std::string_view name, expr *value)
{
    auto found = std::ranges::find_if(module.items, [&](const item &it) {
        return it.kind == item_kind::PARAMETER && !it.param->is_local && it.param->name == name;
    });
    if (found == module.items.end()) {
        return false;
    }
    found->param->value = value;
    return true;
}

// Verilog cuts a value to the parameter's width. A value that depends on another parameter can't
// be cut ahead of time: the bound it has to stay below is returned instead.
long long lowerer::cut_to_width(const parameter &p, const expression_type &type, amount &value)
{
    long long span = 1LL << type.width.value;
    if (value.is_constant()) {
        value.value &= span - 1;
        value.value -= type.is_signed && value.value >= span / 2 ? span : 0;
        return 0;
    }
    if (type.width.value >= 31) { // Verilog can't write a wider bound
        return 0;
    }
    long long wraps_at = type.is_signed ? span / 2 : span;
    if (value.value >= wraps_at || value.value < (type.is_signed ? -wraps_at : 0)) {
        error(p.loc, std::format("'{}' doesn't fit its range", p.name));
    }
    return wraps_at;
}

void lowerer::declare_parameter(const parameter &p, const amount *override_value, binding *block)
{
    expression_type type;
    bool is_integer = p.is_integer;
    if (p.packed.msb) {
        amount msb = evaluate(*p.packed.msb);
        amount lsb = evaluate(*p.packed.lsb);
        type = {add(subtract(msb, lsb), constant_amount(1)), p.is_signed};
    } else if (!is_integer) {
        type = self_type(*p.value);
        is_integer = type.width.is_same(constant_amount(32)) && type.is_signed;
    }
    if (is_integer) {
        type = {constant_amount(32), true};
    }
    amount value = constant_amount(0);
    bool is_wide = !type.width.is_constant() || type.width.value > 63;
    if (is_integer || !is_wide) {
        value = evaluate(*p.value);
    }
    if (is_integer && (value.value > std::numeric_limits<std::int32_t>::max() ||
                       value.value < std::numeric_limits<std::int32_t>::min())) {
        error(p.loc, std::format("'{}' doesn't fit a VHDL integer; give it a range", p.name));
    }
    long long wraps_at = 0;
    if (!is_integer && !is_wide && type.width.value < 63) {
        wraps_at = cut_to_width(p, type, value);
    }
    bool is_local = p.is_local || block;
    symbol *s = nullptr;
    if (block) {
        hb::ir::expr *expansion = nullptr;
        if (is_integer || !is_wide) {
            bool outer = std::exchange(expands_, true);
            expansion =
                value.is_constant() ? integer_constant(value.value) : integer_tree(*p.value);
            expands_ = outer;
        }
        symbol made;
        made.kind = symbol_kind::LOCALPARAM;
        made.name = unique_name(p.name);
        made.loc = p.loc;
        made.expansion = expansion;
        s = &block->bind(p.name, made);
    } else {
        s = declare(p.name, p.loc, is_local ? symbol_kind::LOCALPARAM : symbol_kind::PARAMETER);
    }
    if (!s) {
        return;
    }
    s->wraps_at = wraps_at;
    s->is_signed = type.is_signed;
    s->is_integer = is_integer;
    s->is_vector = !is_integer;
    s->width = type.width;
    s->msb = subtract(type.width, constant_amount(1));
    s->value = value;
    if (!is_local) {
        s->value = override_value ? *override_value : value;
        if (!override_value) {
            s->value.terms = {{std::string(p.name), 1}};
        }
    }
    if (!is_local && options_.is_vhdl93 && !value.is_constant()) {
        error(p.loc, std::format("VHDL-93 can't give '{}' a default that uses another parameter; "
                                 "use --std 08, or set it with -G",
                                 p.name));
    }
    emit_parameter(p, *s, value);
}

// The IR form: a generic for 'parameter', a constant for 'localparam'.
void lowerer::emit_parameter(const parameter &p, const symbol &s, const amount &value)
{
    hb::ir::type kind;
    kind.width = s.is_integer ? 0 : static_cast<int>(s.width.value);
    kind.is_signed = s.is_signed;
    kind.is_vector = p.packed.msb != nullptr || s.width.value > 1;
    // A width that uses another parameter follows it, or it would stay the default's.
    if (!s.is_integer && p.packed.msb && !s.width.is_constant()) {
        if (options_.is_vhdl93 && s.kind == symbol_kind::PARAMETER) {
            error(p.loc, std::format("VHDL-93 can't size '{}' by another parameter; use --std 08",
                                     p.name));
        }
        kind.width_hi_expr = amount_tree(subtract(s.width, constant_amount(1)));
        kind.width_lo_expr = integer_constant(0);
    }
    hb::ir::expr *init = nullptr;
    if (s.is_integer) {
        init = value.is_constant() ? integer_constant(value.value) : integer_tree(*p.value);
    } else {
        init = assigned_value(*p.value, s.width);
    }
    if (s.kind == symbol_kind::PARAMETER) {
        hb::ir::generic g;
        g.name = s.name;
        g.is_typed = !s.is_integer;
        g.kind = kind;
        g.default_expr = init;
        g.line = line_of(p.loc);
        generics_.push_back(g);
        return;
    }
    hb::ir::localparam c;
    c.name = s.name;
    c.kind = kind;
    c.value = init;
    c.function_index = functions_.size(); // after those its value calls
    c.line = line_of(p.loc);
    region_->localparams.push_back(c);
}

void lowerer::declare_range(symbol &s, const decl &d)
{
    if (d.kind == net_kind::INTEGER) {
        s.msb = constant_amount(31);
        s.width = constant_amount(32);
        s.is_vector = true;
        s.is_signed = true;
    } else if (d.packed.msb) {
        s.msb = evaluate(*d.packed.msb);
        s.lsb = evaluate(*d.packed.lsb);
        s.width = add(subtract(s.msb, s.lsb), constant_amount(1));
        s.is_vector = true;
        // A default of zero is fine where the output keeps the parameter and sets it anew.
        bool is_placeholder = !s.width.is_constant();
        if ((s.width.value <= 0 || s.lsb.value < 0) && !is_placeholder) {
            error(d.loc, std::format("'{}': a range must run downward to 0 or above, as in "
                                     "[7:0]",
                                     d.name));
        }
    }
    if (d.unpacked.msb) {
        if (options_.error_on_memory) {
            error(d.loc, std::format("--opt memory=error: '{}' is a memory", d.name));
        }
        s.is_memory = true;
        s.first = evaluate(*d.unpacked.msb);
        s.last = evaluate(*d.unpacked.lsb);
    }
}

// A port may be declared in two steps: 'output y;' then 'reg y;'.
void lowerer::declare_signal(const decl &d)
{
    symbol *s = find(d.name);
    if (s) {
        bool completes_port = s->dir != direction::NONE && !s->has_body_declaration &&
                              d.dir == direction::NONE && d.kind != net_kind::NONE;
        if (!completes_port) {
            error(d.loc, std::format("'{}' is declared more than once", d.name));
            return;
        }
        s->has_body_declaration = true;
        s->kind = is_variable_kind(d.kind) ? symbol_kind::VARIABLE : symbol_kind::NET;
        s->is_signed = s->is_signed || d.is_signed;
        if (d.packed.msb) {
            amount width = s->width;
            bool had_range = s->is_vector;
            declare_range(*s, d);
            if (had_range && !s->width.is_same(width)) {
                error(d.loc, std::format("'{}' has two different ranges", d.name));
            }
        }
        s->init = d.init ? d.init : s->init;
        return;
    }
    s = declare(d.name, d.loc, is_variable_kind(d.kind) ? symbol_kind::VARIABLE : symbol_kind::NET);
    s->dir = d.dir;
    s->has_body_declaration = d.kind != net_kind::NONE;
    s->is_signed = d.is_signed;
    s->init = d.init;
    declare_range(*s, d);
}

hb::ir::type lowerer::ir_type(const symbol &s)
{
    hb::ir::type kind;
    kind.width = static_cast<int>(s.width.value);
    kind.is_signed = s.is_signed;
    kind.is_vector = s.is_vector;
    kind.low = static_cast<int>(s.lsb.value);
    if (!s.msb.is_constant() || !s.lsb.is_constant()) {
        kind.width_hi_expr = amount_tree(s.msb);
        kind.width_lo_expr = amount_tree(s.lsb);
    }
    if (s.is_memory) {
        long long depth = s.first.value - s.last.value;
        kind.array_depth = static_cast<int>((depth < 0 ? -depth : depth) + 1);
        kind.array_left = static_cast<int>(s.first.value);
        kind.array_right = static_cast<int>(s.last.value);
        kind.array_descending = s.first.value > s.last.value;
        if (!s.first.is_constant() || !s.last.is_constant()) {
            kind.array_left_expr = amount_tree(s.first);
            kind.array_right_expr = amount_tree(s.last);
        }
    }
    return kind;
}

// An undeclared name that is driven or connected is a one-bit wire, unless that is turned off.
void lowerer::declare_implicit(const expr &e)
{
    if (e.kind == expr_kind::CONCAT) {
        for (const expr *part : e.args) {
            declare_implicit(*part);
        }
        return;
    }
    if (e.kind != expr_kind::NAME || find(e.text)) {
        return;
    }
    if (module_.has_no_implicit_nets || !options_.declare_implicit) {
        error(e.loc, std::format("'{}' isn't declared", e.text));
        return;
    }
    symbol *s = declare(e.text, e.loc, symbol_kind::NET);
    s->is_implicit = true;
}

// Ports in header order; every other declared net or variable is a signal.
void lowerer::build_interface(hb::ir::module &m)
{
    std::vector<hb::ir::port> ports;
    for (std::string_view name : module_.port_order) {
        const symbol *s = find(name);
        if (!s || s->dir == direction::NONE) {
            error(module_.loc, std::format("port '{}' has no 'input' or 'output'", name));
            continue;
        }
        if (s->is_memory) {
            error(s->loc, "a memory can't be a port");
        }
        if (s->dir == direction::INOUT && options_.error_on_inout) {
            error(s->loc, std::format("--opt inout=error: '{}' is an inout port", s->name));
        }
        hb::ir::port p;
        p.name = s->name;
        p.dir = hb::ir::port_dir::INOUT;
        if (s->dir == direction::INPUT) {
            p.dir = hb::ir::port_dir::INPUT;
        } else if (s->dir == direction::OUTPUT) {
            p.dir = hb::ir::port_dir::OUTPUT;
        }
        p.kind = ir_type(*s);
        p.line = line_of(s->loc);
        if (auto init = initial_values_.find(name); init != initial_values_.end()) {
            p.init = init->second;
        }
        ports.push_back(p);
    }
    std::vector<hb::ir::signal> signals;
    for (std::string_view name : declared_) {
        const symbol &s = *find(name);
        bool is_only_counter = s.is_loop_counter && !s.is_used;
        if (s.is_constant() || s.dir != direction::NONE || is_only_counter) {
            continue;
        }
        signals.push_back(signal_of(s));
    }
    signals.insert(signals.end(), body_.signals.begin(), body_.signals.end()); // generated ones
    m.ports = hb::common::make_array<hb::ir::port>(arena_, ports);
    m.signals = hb::common::make_array<hb::ir::signal>(arena_, signals);
}

hb::ir::signal lowerer::signal_of(const symbol &s)
{
    hb::ir::signal signal;
    signal.name = s.name;
    signal.kind = ir_type(s);
    signal.line = line_of(s.loc);
    if (auto init = initial_values_.find(s.name); init != initial_values_.end()) {
        std::vector<hb::ir::expr *> values = {init->second};
        signal.init_values = hb::common::make_array<hb::ir::expr *>(arena_, values);
    } else if (auto words = memory_values_.find(s.name); words != memory_values_.end()) {
        signal.init_values = hb::common::make_array<hb::ir::expr *>(arena_, words->second);
    }
    return signal;
}

hb::ir::signal lowerer::vector_signal(std::string_view name, const expression_type &type,
                                      location loc)
{
    hb::ir::signal signal;
    signal.name = name;
    signal.kind.width = static_cast<int>(type.width.value);
    signal.kind.is_signed = type.is_signed;
    signal.kind.is_vector = type.width.value > 1 || !type.width.is_constant();
    if (!type.width.is_constant()) {
        signal.kind.width_hi_expr = amount_tree(subtract(type.width, constant_amount(1)));
        signal.kind.width_lo_expr = integer_constant(0);
    }
    signal.line = line_of(loc);
    return signal;
}

void lowerer::add_signal(std::string_view name, const expression_type &type, location loc)
{
    region_->signals.push_back(vector_signal(name, type, loc));
}

// The `width` bits below bit `above` of the `total`-bit value named `whole`.
hb::ir::expr *lowerer::field_of(std::string_view whole, const amount &total, const amount &above,
                                const amount &width)
{
    hb::ir::expr *name = node(hb::ir::expr_kind::NAME, total, false);
    name->text = whole;
    hb::ir::expr *slice = node(hb::ir::expr_kind::SLICE, width, false);
    slice->a = name;
    amount high = subtract(above, constant_amount(1));
    amount low = subtract(above, width);
    slice->slice_hi = static_cast<int>(high.value);
    slice->slice_lo = static_cast<int>(low.value);
    if (!high.is_constant() || !low.is_constant()) {
        slice->slice_hi_expr = amount_tree(high);
        slice->slice_lo_expr = amount_tree(low);
    }
    return slice;
}

void lowerer::lower_continuous(const expr &lhs, const expr &rhs, location loc)
{
    declare_implicit(lhs);
    std::vector<const expr *> parts;
    if (lhs.kind == expr_kind::CONCAT) {
        parts.assign(lhs.args.begin(), lhs.args.end());
    } else {
        parts.push_back(&lhs);
    }
    std::vector<target> targets;
    amount total = constant_amount(0);
    for (const expr *part : parts) {
        target to;
        if (part->kind == expr_kind::CONCAT) {
            error(part->loc, "nested concatenations can't be assigned to yet");
            return;
        }
        if (!lower_target(*part, to)) {
            return;
        }
        if (to.signal->kind == symbol_kind::VARIABLE && !module_.is_sv) {
            error(part->loc, std::format("'{}' is a 'reg'; assign to it in an 'always' block",
                                         to.signal->name));
        }
        total = add(total, to.width);
        targets.push_back(to);
    }
    hb::ir::expr *value = assigned_value(rhs, total);
    assign_targets(targets, value, total, loc);
}

// More than one target takes its bits from a signal holding the whole value.
void lowerer::assign_targets(const std::vector<target> &targets, hb::ir::expr *value,
                             const amount &total, location loc)
{
    std::string_view temp;
    if (targets.size() > 1) {
        temp = unique_name(std::format("{}_cat", targets.front().signal->name));
        add_signal(temp, {total, false}, loc);
        hb::ir::concurrent_assign store;
        store.target = temp;
        store.value = value;
        store.line = line_of(loc);
        region_->assigns.push_back(store);
    }
    amount above = total;
    for (const target &to : targets) {
        hb::ir::concurrent_assign a;
        a.target = to.signal->name;
        a.target_expr = to.select;
        a.value = value;
        a.line = line_of(loc);
        if (!temp.empty()) {
            a.value = field_of(temp, total, above, to.width);
            above = subtract(above, to.width);
        }
        region_->assigns.push_back(a);
    }
}

// Initial values first, so that the signals and variables made later carry them.
void lowerer::lower_items(std::span<const item> items)
{
    for (const item &it : items) {
        bool is_initial = it.kind == item_kind::INITIAL;
        bool is_start = it.kind == item_kind::DECL && it.declaration->init &&
                        it.declaration->kind != net_kind::WIRE;
        if ((is_initial || is_start) && options_.initial != initial_style::VALUES) {
            if (options_.initial == initial_style::ERROR) {
                error(it.loc, "--opt initial=error: initial values aren't allowed");
            }
            continue;
        }
        if (is_initial) {
            lower_initial(*it.body);
        } else if (it.kind == item_kind::DECL && it.declaration->init) {
            const decl &d = *it.declaration;
            symbol *s = find(d.name);
            if (s && s->kind == symbol_kind::VARIABLE && is_constant_expression(*d.init)) {
                initial_values_[s->name] = assigned_value(*d.init, s->width);
            } else if (s && s->kind == symbol_kind::VARIABLE) {
                error(d.loc, "a 'reg' can only start at a constant");
            }
        }
    }
    for (const item &it : items) {
        lower_item(it);
    }
}

void lowerer::lower_item(const item &it)
{
    switch (it.kind) {
    case item_kind::ASSIGN:
        lower_continuous(*it.target, *it.value, it.loc);
        break;
    case item_kind::ALWAYS:
        lower_always(it);
        break;
    case item_kind::INSTANCE:
        lower_instance(it);
        break;
    case item_kind::DECL: {
        const symbol *s = it.declaration->init ? find(it.declaration->name) : nullptr;
        if (s && s->kind == symbol_kind::NET) { // 'wire a = b;'
            expr name;
            name.text = it.declaration->name;
            name.loc = it.loc;
            lower_continuous(name, *it.declaration->init, it.loc);
        }
        break;
    }
    case item_kind::GENERATE_IF:
        lower_generate_if(it);
        break;
    case item_kind::GENERATE_FOR:
        lower_generate_for(it);
        break;
    case item_kind::GENERATE_BLOCK: {
        item always;
        always.kind = item_kind::GENERATE_IF;
        always.loc = it.loc;
        always.then_block = it.then_block;
        lower_generate_if(always);
        break;
    }
    case item_kind::TYPEDEF: // the desugaring leaves none of these
    case item_kind::IMPORT:
    case item_kind::PARAMETER: // declared ahead of everything else
    case item_kind::INITIAL:   // lower_items
    case item_kind::ROUTINE:   // lowered where it is first used
    case item_kind::GENVAR:    // bound by its loop
        break;
    }
}

hb::ir::module *lowerer::run()
{
    errors_before_ = diagnostics_.error_count();
    collect_routines(module_.items); // a constant may call one
    for (const item &it : module_.items) {
        if (it.kind == item_kind::PARAMETER) {
            declare_parameter(*it.param, nullptr);
        } else if (it.kind == item_kind::DECL) {
            declare_signal(*it.declaration);
        }
    }
    if (diagnostics_.error_count() != errors_before_) {
        return nullptr;
    }
    lower_items(module_.items);
    for (const auto &[name, sub] : routines_) {
        if (sub->is_function) {
            lower_function(name, sub->loc); // an unused one is converted too
        }
    }
    auto *m = arena_.make<hb::ir::module>();
    m->name = module_.name;
    m->line = module_.loc.line;
    m->architecture_line = module_.loc.line;
    m->is_case_sensitive = true;
    build_interface(*m);
    write_out_header(*m); // a generic or port can't name a constant declared inside
    check_drivers(body_, false);
    m->generics = hb::common::make_array<hb::ir::generic>(arena_, generics_);
    m->localparams = hb::common::make_array<hb::ir::localparam>(arena_, body_.localparams);
    m->assigns = hb::common::make_array<hb::ir::concurrent_assign>(arena_, body_.assigns);
    m->processes = hb::common::make_array<hb::ir::process>(arena_, body_.processes);
    m->instances = hb::common::make_array<hb::ir::instance>(arena_, body_.instances);
    m->generates = hb::common::make_array<hb::ir::generate *>(arena_, body_.generates);
    m->functions = hb::common::make_array<hb::ir::function>(arena_, functions_);
    m->elaboration_checks = hb::common::make_array<hb::ir::expr *>(arena_, checks_);
    if (diagnostics_.error_count() != errors_before_) {
        return nullptr;
    }
    infer_numeric_types(*m);
    return m;
}

// The header comes before the body's 'localparam's and can't name them: their values go there.
const hb::ir::expr *lowerer::without_locals(const hb::ir::expr *e)
{
    if (!e) {
        return nullptr;
    }
    if (e->kind == hb::ir::expr_kind::NAME) {
        for (const hb::ir::localparam &c : body_.localparams) {
            if (c.name == e->text) {
                const hb::ir::expr *value = c.value;
                while (value->kind == hb::ir::expr_kind::RESIZE) {
                    value = value->a;
                }
                return without_locals(value);
            }
        }
        return e;
    }
    auto *made = arena_.make<hb::ir::expr>(*e);
    for (hb::ir::expr **child : {&made->a, &made->b, &made->c}) {
        *child = hb::ir::shared(without_locals(*child));
    }
    // A width says the same names: that of a literal, or of a slice.
    made->width_expr = without_locals(made->width_expr);
    made->slice_hi_expr = hb::ir::shared(without_locals(made->slice_hi_expr));
    made->slice_lo_expr = hb::ir::shared(without_locals(made->slice_lo_expr));
    made->indexed_width_expr = hb::ir::shared(without_locals(made->indexed_width_expr));
    std::vector<hb::ir::expr *> args;
    for (const hb::ir::expr *arg : e->args) {
        args.push_back(hb::ir::shared(without_locals(arg)));
    }
    made->args = hb::common::make_array<hb::ir::expr *>(arena_, args);
    return made;
}

void lowerer::write_out_header(hb::ir::module &m)
{
    auto rewrite = [this](hb::ir::type &kind) {
        kind.width_hi_expr = without_locals(kind.width_hi_expr);
        kind.width_lo_expr = without_locals(kind.width_lo_expr);
        kind.array_left_expr = without_locals(kind.array_left_expr);
        kind.array_right_expr = without_locals(kind.array_right_expr);
    };
    for (hb::ir::generic &g : generics_) {
        rewrite(g.kind);
        g.default_expr = hb::ir::shared(without_locals(g.default_expr));
    }
    for (hb::ir::port &p : m.ports) {
        rewrite(p.kind);
    }
}

hb::ir::module *lower(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                      const module_map &modules, const module_decl &module,
                      const lower_options &options)
{
    return lowerer(arena, diagnostics, modules, module, options).run();
}

} // namespace hb::verilog
