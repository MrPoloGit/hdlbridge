// upgrade.cpp - finds state signals and their constants, and provably unique cases.
// SPDX-License-Identifier: Apache-2.0
#include "ir/upgrade.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ir/walk.hpp"

namespace hb::ir
{

namespace
{

using value_t = std::uint64_t;

// The number a literal stands for, if it is all 0 and 1.
std::optional<value_t> constant_of(const expr &e)
{
    if (e.kind == expr_kind::SIGNED_CAST) {
        return constant_of(*e.a);
    }
    bool is_bits = e.kind == expr_kind::BIT_CONST || e.kind == expr_kind::BIT_VECTOR_CONST;
    if (!is_bits && e.kind != expr_kind::INT_CONST) {
        return std::nullopt;
    }
    value_t base = is_bits ? 2 : 10;
    if (e.text.empty() || e.text.size() > (is_bits ? 62U : 18U)) {
        return std::nullopt;
    }
    value_t out = 0;
    for (char c : e.text) {
        if (c < '0' || c >= static_cast<char>('0' + base)) {
            return std::nullopt;
        }
        out = out * base + static_cast<value_t>(c - '0');
    }
    return out;
}

bool is_zeros(const expr &e)
{
    if (e.kind == expr_kind::REPLICATE || e.kind == expr_kind::FILL) {
        return is_zeros(*e.a);
    }
    return constant_of(e) == value_t{0};
}

// A plain unsigned vector: what can hold an enumeration.
bool is_vector_of_bits(const type &t)
{
    return t.width >= 1 && !t.is_signed && t.array_depth == 0 && t.width_expr.empty() &&
           !t.width_hi_expr && t.enum_type_name.empty() && t.record_type_name.empty() &&
           !t.is_string && !t.is_char;
}

struct literal_info {
    value_t value = 0;
    int width = 0; // 0: an 'integer' constant, which an enum would narrow
};

// A value given to a signal that must become one of its group's literals.
struct constant_use {
    std::string_view signal;
    value_t value = 0;
    expr **slot = nullptr;
};

// Which signals only hold named constants. Signals and constants that meet (assigned, compared,
// matched) share a group; one use an enum can't express drops the whole group.
class enum_finder
{
  public:
    enum_finder(module &m, hb::common::arena &arena) : m_(m), arena_(arena) {}
    void run();

  private:
    void collect_names(const region &r, bool is_top);
    void collect_locals(std::span<stmt *const> body);
    void collect_candidates();

    std::string_view signal_of(const expr *e) const;
    std::string_view literal_of(const expr *e) const;
    std::string_view widened_signal(const expr *e) const;
    std::string_view find(std::string_view name);
    void join(std::string_view a, std::string_view b);
    void drop(std::string_view name) { dropped_.insert(name); }
    void drop_roots(const expr *e);

    void read(expr *e);
    bool read_comparison(expr &e);
    void assign(std::string_view target, expr *&slot, bool is_outermost);
    void statements(std::span<stmt *> body);
    void assignment(stmt &s);
    void case_statement(stmt &s);
    void instance_ports(instance &inst);
    void walk(region &r);
    void walk_module();

    void apply();
    void name_uses(const std::map<std::string_view, std::string_view> &typed);
    bool is_valid(const std::vector<std::string_view> &literals,
                  const std::vector<std::string_view> &signals);
    std::string_view type_name(std::string_view base);
    expr *name_of(std::string_view literal, int width);

    module &m_;
    hb::common::arena &arena_;
    std::map<std::string_view, literal_info> literals_;
    std::map<std::string_view, signal *> signals_;
    std::map<std::string_view, std::string_view> parent_;
    std::set<std::string_view> dropped_;
    std::set<std::string> names_;           // every name the module declares
    std::set<std::string_view> redeclared_; // those declared again inside: left alone
    std::vector<constant_use> required_;    // assigned: must be a literal
    std::vector<constant_use> optional_;    // compared or matched: named if it is one
    std::vector<expr **> casts_;            // '?:' values, which SV wants cast to the enum
    std::vector<std::string_view> cast_to_; // the signal each of 'casts_' is assigned to
    std::vector<std::pair<expr **, std::string_view>> renamed_; // slot, what it now names
};

void enum_finder::collect_locals(std::span<stmt *const> body)
{
    for_each_stmt(body, [&](const stmt &s) {
        if (!s.loop_var.empty()) {
            redeclared_.insert(s.loop_var);
        }
    });
}

void enum_finder::collect_names(const region &r, bool is_top)
{
    auto note = [&](std::string_view name) {
        names_.emplace(name);
        if (!is_top) {
            redeclared_.insert(name);
        }
    };
    for (const signal &s : r.signals) {
        note(s.name);
    }
    for (const localparam &p : r.localparams) {
        note(p.name);
    }
    for (const process &p : r.processes) {
        for (const signal &s : p.locals) {
            redeclared_.insert(s.name);
        }
        collect_locals(p.body);
    }
    for (const instance &i : r.instances) {
        names_.emplace(i.label);
    }
    for (const generate *g : r.generates) {
        names_.emplace(g->label);
        redeclared_.insert(g->genvar);
        for (const generate_arm &arm : g->arms) {
            collect_names(arm.body, false);
        }
    }
    for (const function &f : r.functions) {
        names_.emplace(f.name);
        for (const param &p : f.params) {
            redeclared_.insert(p.name);
        }
        for (const signal &s : f.locals) {
            redeclared_.insert(s.name);
        }
        collect_locals(f.body);
    }
}

void enum_finder::collect_candidates()
{
    collect_names(m_, true);
    for (const port &p : m_.ports) {
        names_.emplace(p.name);
    }
    for (const generic &g : m_.generics) {
        names_.emplace(g.name);
    }
    for (const localparam &p : m_.localparams) {
        std::optional<value_t> value = p.value ? constant_of(*p.value) : std::nullopt;
        bool is_integer = p.kind.width == 0 && p.kind.width_expr.empty() && !p.kind.width_hi_expr;
        if (value && !redeclared_.contains(p.name) && (is_integer || is_vector_of_bits(p.kind))) {
            literals_[p.name] = {*value, p.kind.width};
        }
    }
    for (signal &s : m_.signals) {
        if (is_vector_of_bits(s.kind) && !redeclared_.contains(s.name)) {
            signals_[s.name] = &s;
        }
    }
}

std::string_view enum_finder::signal_of(const expr *e) const
{
    bool is_signal = e && e->kind == expr_kind::NAME && signals_.contains(e->text);
    return is_signal ? e->text : std::string_view{};
}

// A constant, also as the Verilog rewrite cuts an 'integer' one to size: '$signed(B[0])'.
std::string_view enum_finder::literal_of(const expr *e) const
{
    while (e && (e->kind == expr_kind::SIGNED_CAST || e->kind == expr_kind::SIZE_CAST ||
                 e->kind == expr_kind::RESIZE)) {
        e = e->a; // is_valid() checks that the value fits the signal
    }
    if (e && (e->kind == expr_kind::INDEX || e->kind == expr_kind::SLICE)) {
        bool from_zero = e->kind == expr_kind::SLICE ? e->slice_lo == 0 && !e->slice_lo_expr
                                                     : constant_of(*e->b) == value_t{0};
        e = from_zero && e->a->kind == expr_kind::NAME ? e->a : nullptr;
    }
    bool is_literal = e && e->kind == expr_kind::NAME && literals_.contains(e->text);
    return is_literal ? e->text : std::string_view{};
}

// A signal, also as the rewrite widens one to meet an 'integer': '{31'b0, state}'.
std::string_view enum_finder::widened_signal(const expr *e) const
{
    if (e && e->kind == expr_kind::BINARY && e->bop == binary_op::CONCAT && is_zeros(*e->a)) {
        return signal_of(e->b);
    }
    return signal_of(e);
}

std::string_view enum_finder::find(std::string_view name)
{
    auto it = parent_.find(name);
    if (it == parent_.end() || it->second == name) {
        return name;
    }
    std::string_view root = find(it->second);
    it->second = root;
    return root;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the two go into one group
void enum_finder::join(std::string_view a, std::string_view b)
{
    std::string_view left = find(a);
    std::string_view right = find(b);
    parent_.try_emplace(left, left);
    parent_[right] = left;
}

// Every signal named in a target: written in part, or by something that isn't the enum.
void enum_finder::drop_roots(const expr *e)
{
    if (!e) {
        return;
    }
    if (std::string_view name = signal_of(e); !name.empty()) {
        drop(name);
    }
    for_each_child(*e, [&](const expr &child) { drop_roots(&child); });
}

// 'e' read for its value. A sized constant or an enum signal may be used so; an 'integer'
// constant may not, having another width as a literal of the enum.
void enum_finder::read(expr *e)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME) {
        auto it = literals_.find(e->text);
        if (it != literals_.end() && it->second.width == 0) {
            drop(e->text);
        }
        return;
    }
    if ((e->kind == expr_kind::INDEX || e->kind == expr_kind::SLICE) && !signal_of(e->a).empty()) {
        drop(signal_of(e->a)); // a bit of an enum is not one of its values
    }
    bool is_equality =
        e->kind == expr_kind::BINARY && (e->bop == binary_op::EQ || e->bop == binary_op::NEQ);
    if (is_equality && read_comparison(*e)) {
        return;
    }
    for (expr *child :
         {e->a, e->b, e->c, e->slice_hi_expr, e->slice_lo_expr, e->indexed_width_expr}) {
        read(child);
    }
    for (std::span<expr *> list : {e->args, e->keys}) {
        for (expr *child : list) {
            read(child);
        }
    }
}

// '==' or '!=' with an enum signal on one side. False if it is neither side's business.
bool enum_finder::read_comparison(expr &e)
{
    for (auto [mine, other] : {std::pair{&e.a, &e.b}, std::pair{&e.b, &e.a}}) {
        std::string_view name = widened_signal(*mine);
        if (name.empty()) {
            continue;
        }
        std::string_view with_literal = literal_of(*other);
        std::optional<value_t> value = constant_of(**other);
        if (!with_literal.empty()) {
            join(name, with_literal);
            renamed_.emplace_back(other, with_literal);
        } else if (!widened_signal(*other).empty()) {
            join(name, widened_signal(*other));
        } else if (value) {
            optional_.push_back({name, *value, other});
        } else {
            read(*other);
            return signal_of(*mine).empty() ? (drop(name), true) : true;
        }
        if (signal_of(*mine).empty()) { // widened: compare the signal itself
            renamed_.emplace_back(mine, name);
        }
        return true;
    }
    return false;
}

void enum_finder::assign(std::string_view target, expr *&slot, bool is_outermost)
{
    if (!slot) {
        return;
    }
    if (std::string_view literal = literal_of(slot); !literal.empty()) {
        join(target, literal);
        renamed_.emplace_back(&slot, literal);
    } else if (std::string_view other = signal_of(slot); !other.empty()) {
        join(target, other);
    } else if (std::optional<value_t> value = constant_of(*slot)) {
        required_.push_back({target, *value, &slot});
    } else if (slot->kind == expr_kind::COND) {
        read(slot->a);
        assign(target, slot->b, false);
        assign(target, slot->c, false);
        if (is_outermost) {
            casts_.push_back(&slot);
            cast_to_.push_back(target);
        }
    } else {
        drop(target);
        read(slot);
    }
}

void enum_finder::assignment(stmt &s)
{
    const expr *whole = s.target_expr;
    std::string_view name = whole ? signal_of(whole) : std::string_view{};
    if (!whole && signals_.contains(s.target)) {
        name = s.target;
    }
    bool is_part = s.index || !s.field.empty();
    if (!name.empty() && !is_part) {
        assign(name, s.value, true);
        return;
    }
    if (whole) {
        drop_roots(whole);
    } else if (!name.empty()) {
        drop(name);
    }
    read(s.index);
    read(s.value);
    if (whole && whole->kind != expr_kind::NAME) {
        for_each_child(*whole, [&](const expr &child) {
            read(const_cast<expr *>(&child)); // NOLINT(*-const-cast): the indexes of a target
        });
    }
}

void enum_finder::case_statement(stmt &s)
{
    std::string_view name = widened_signal(s.selector);
    if (name.empty()) {
        read(s.selector);
    } else if (signal_of(s.selector).empty()) {
        renamed_.emplace_back(&s.selector, name);
    }
    bool is_widened = !name.empty() && signal_of(s.selector).empty();
    for (case_choice &c : s.cases) {
        for (expr *&value : c.values) {
            std::string_view literal = literal_of(value);
            std::optional<value_t> constant = constant_of(*value);
            if (!name.empty() && !literal.empty()) {
                join(name, literal);
                renamed_.emplace_back(&value, literal);
            } else if (!name.empty() && constant) {
                // A widened selector needs every label to be a literal once it is narrowed.
                (is_widened ? required_ : optional_).push_back({name, *constant, &value});
            } else {
                if (is_widened) {
                    drop(name);
                }
                read(value);
            }
        }
        statements(c.body);
    }
}

void enum_finder::statements(std::span<stmt *> body)
{
    for (stmt *s : body) {
        if (s->kind == stmt_kind::ASSIGN) {
            assignment(*s);
            continue;
        }
        if (s->kind == stmt_kind::CASE_STMT) {
            case_statement(*s);
            continue;
        }
        read(s->value);
        read(s->loop_first_expr);
        read(s->loop_last_expr);
        for (if_branch &b : s->branches) {
            read(b.condition);
            statements(b.body);
        }
        for (expr *arg : s->assert_args) {
            read(arg);
        }
        for (expr *arg : s->call_args) {
            drop_roots(arg); // a task may write it
            read(arg);
        }
        statements(s->body);
    }
}

void enum_finder::instance_ports(instance &inst)
{
    for (connection &c : inst.ports) {
        if (c.dir != port_dir::INPUT) {
            drop_roots(c.actual); // driven from inside, by a plain vector
        }
        read(c.actual);
    }
    for (connection &c : inst.generics) {
        read(c.actual);
    }
}

void enum_finder::walk(region &r)
{
    for (localparam &p : r.localparams) {
        read(p.value);
    }
    for (function &f : r.functions) {
        statements(f.body);
    }
    for (concurrent_assign &a : r.assigns) {
        stmt as_stmt;
        as_stmt.target = a.target;
        as_stmt.index = a.index;
        as_stmt.field = a.field;
        as_stmt.target_expr = a.target_expr;
        std::string_view name = a.target_expr ? signal_of(a.target_expr) : a.target;
        if (signals_.contains(name) && !a.index && a.field.empty()) {
            assign(name, a.value, true); // the slot itself, so that it can be renamed
        } else {
            as_stmt.value = a.value;
            assignment(as_stmt);
        }
    }
    for (process &p : r.processes) {
        statements(p.body);
        for (procedure *made : p.procedures) {
            statements(made->body);
        }
    }
    for (instance &i : r.instances) {
        instance_ports(i);
    }
    for (generate *g : r.generates) {
        read(g->first);
        read(g->last);
        for (generate_arm &arm : g->arms) {
            read(arm.condition);
            walk(arm.body);
        }
    }
}

void enum_finder::walk_module()
{
    walk(m_);
    for (expr *check : m_.elaboration_checks) {
        read(check);
    }
    for (port &p : m_.ports) {
        read(const_cast<expr *>(p.init)); // NOLINT(*-const-cast): read only
    }
    for (signal &s : m_.signals) {
        if (!signals_.contains(s.name)) {
            for (expr *value : s.init_values) {
                read(value);
            }
        } else if (!s.init_values.empty()) {
            assign(s.name, s.init_values[0], false);
        }
    }
    // A constant that sizes something stays an 'integer'.
    auto sizes = [&](const type &t) {
        for (const auto &[name, info] : literals_) {
            if (info.width == 0 && t.width_expr.find(name) != std::string_view::npos) {
                drop(name);
            }
        }
        for (const expr *bound : {t.width_hi_expr, t.array_left_expr, t.array_right_expr}) {
            read(const_cast<expr *>(bound)); // NOLINT(*-const-cast): read only
        }
    };
    for (const signal &s : m_.signals) {
        sizes(s.kind);
    }
    for (const port &p : m_.ports) {
        sizes(p.kind);
    }
}

bool enum_finder::is_valid(const std::vector<std::string_view> &literals,
                           const std::vector<std::string_view> &signals)
{
    if (literals.size() < 2 || signals.empty()) {
        return false;
    }
    int width = signals_.at(signals.front())->kind.width;
    std::set<value_t> values;
    for (std::string_view name : literals) {
        const literal_info &info = literals_.at(name);
        bool fits = info.width ? info.width == width : width < 62 && (info.value >> width) == 0;
        if (!fits || !values.insert(info.value).second) {
            return false;
        }
    }
    std::string_view group = find(signals.front());
    bool all_fit = std::ranges::all_of(
        signals, [&](std::string_view s) { return signals_.at(s)->kind.width == width; });
    return all_fit && std::ranges::all_of(required_, [&](const constant_use &use) {
               return find(use.signal) != group || values.contains(use.value);
           });
}

std::string_view enum_finder::type_name(std::string_view base)
{
    std::string name = std::format("{}_t", base);
    for (int i = 2; names_.contains(name); ++i) {
        name = std::format("{}_t{}", base, i);
    }
    names_.insert(name);
    std::span<char> kept = hb::common::make_array<char>(arena_, name);
    return {kept.data(), kept.size()};
}

expr *enum_finder::name_of(std::string_view literal, int width)
{
    auto *out = arena_.make<expr>();
    out->kind = expr_kind::NAME;
    out->text = literal;
    out->width = width;
    return out;
}

// Writes the literals' names where the typed signals' values are written, and the casts.
void enum_finder::name_uses(const std::map<std::string_view, std::string_view> &typed)
{
    auto named = [&](const constant_use &use) {
        for (const auto &[literal, info] : literals_) {
            if (typed.contains(use.signal) && typed.contains(literal) &&
                typed.at(literal) == typed.at(use.signal) && info.value == use.value) {
                *use.slot = name_of(literal, signals_.at(use.signal)->kind.width);
            }
        }
    };
    std::ranges::for_each(required_, named);
    std::ranges::for_each(optional_, named);
    for (const auto &[slot, name] : renamed_) {
        if (typed.contains(name)) {
            int width = signals_.contains(name) ? signals_.at(name)->kind.width : 0;
            *slot = name_of(name, width);
        }
    }
    for (std::size_t i = 0; i < casts_.size(); ++i) {
        if (typed.contains(cast_to_[i])) { // SV's cast "name'(..)" is spelled like a call
            auto *cast = arena_.make<expr>();
            cast->kind = expr_kind::CALL;
            std::string text = std::format("{}'", typed.at(cast_to_[i]));
            std::span<char> kept = hb::common::make_array<char>(arena_, text);
            cast->text = {kept.data(), kept.size()};
            cast->args = hb::common::make_array<expr *>(arena_, std::vector<expr *>{*casts_[i]});
            *casts_[i] = cast;
        }
    }
}

// Declares an enum for each group that holds, and names it where its values are used.
void enum_finder::apply()
{
    std::map<std::string_view,
             std::pair<std::vector<std::string_view>, std::vector<std::string_view>>>
        groups;
    std::set<std::string_view> broken;
    for (std::string_view name : dropped_) {
        broken.insert(find(name));
    }
    for (const localparam &p : m_.localparams) { // in declaration order
        if (literals_.contains(p.name) && parent_.contains(find(p.name))) {
            groups[find(p.name)].first.push_back(p.name);
        }
    }
    for (const signal &s : m_.signals) {
        if (signals_.contains(s.name) && parent_.contains(find(s.name))) {
            groups[find(s.name)].second.push_back(s.name);
        }
    }
    std::vector<enum_type> types(m_.enum_types.begin(), m_.enum_types.end());
    std::map<std::string_view, std::string_view> typed; // signal or literal, to its enum
    std::set<std::string_view> moved;
    for (const signal &s : m_.signals) { // the first signal of a group names its type
        auto group = signals_.contains(s.name) ? groups.find(find(s.name)) : groups.end();
        if (group == groups.end() || broken.contains(group->first) || typed.contains(s.name) ||
            !is_valid(group->second.first, group->second.second)) {
            continue;
        }
        auto [literals, signals] = group->second;
        std::ranges::stable_sort(literals, {},
                                 [&](std::string_view l) { return literals_.at(l).value; });
        enum_type made;
        made.name = type_name(s.name);
        made.width = s.kind.width;
        std::vector<std::string_view> encodings;
        for (std::string_view literal : literals) {
            std::string bits;
            for (int i = made.width - 1; i >= 0; --i) {
                bits += ((literals_.at(literal).value >> i) & 1U) ? '1' : '0';
            }
            std::string text = std::format("{}'b{}", made.width, bits);
            std::span<char> kept = hb::common::make_array<char>(arena_, text);
            encodings.emplace_back(kept.data(), kept.size());
            moved.insert(literal);
            typed[literal] = made.name;
        }
        for (std::string_view name : signals) {
            typed[name] = made.name;
            signals_.at(name)->kind.enum_type_name = made.name;
        }
        made.literals = hb::common::make_array<std::string_view>(arena_, literals);
        made.values = hb::common::make_array<std::string_view>(arena_, encodings);
        types.push_back(made);
    }
    if (moved.empty()) {
        return;
    }
    name_uses(typed);
    std::vector<localparam> kept;
    std::ranges::copy_if(m_.localparams, std::back_inserter(kept),
                         [&](const localparam &p) { return !moved.contains(p.name); });
    m_.localparams = hb::common::make_array<localparam>(arena_, kept);
    m_.enum_types = hb::common::make_array<enum_type>(arena_, types);
}

void enum_finder::run()
{
    collect_candidates();
    if (literals_.empty() || signals_.empty()) {
        return;
    }
    walk_module();
    apply();
}

// 'unique' says no two labels match, and that one does. With constant labels all different, and a
// 'default' or every value of the selector among them, both are certain.
class unique_marker
{
  public:
    explicit unique_marker(const module &m)
    {
        for (const localparam &p : m.localparams) {
            if (std::optional<value_t> value = p.value ? constant_of(*p.value) : std::nullopt) {
                constants_[p.name] = *value;
            }
        }
        for (const enum_type &e : m.enum_types) {
            for (std::size_t i = 0; i < e.values.size(); ++i) {
                std::string_view bits = e.values[i].substr(e.values[i].find('b') + 1);
                expr literal;
                literal.kind = expr_kind::BIT_VECTOR_CONST;
                literal.text = bits;
                constants_[e.literals[i]] = constant_of(literal).value_or(0);
            }
        }
    }

    void region_of(const region &r)
    {
        for (const process &p : r.processes) {
            body(p.body);
        }
        for (const function &f : r.functions) {
            body(f.body);
        }
        for (const generate *g : r.generates) {
            for (const generate_arm &arm : g->arms) {
                if (arm.body.localparams.empty()) { // its names could hide the module's
                    region_of(arm.body);
                }
            }
        }
    }

  private:
    void body(std::span<stmt *> statements)
    {
        for (stmt *s : statements) {
            if (s->kind == stmt_kind::CASE_STMT && !s->is_matching) {
                s->is_unique = is_unique(*s);
            }
            for (if_branch &b : s->branches) {
                body(b.body);
            }
            for (case_choice &c : s->cases) {
                body(c.body);
            }
            body(s->body);
        }
    }

    bool is_unique(const stmt &s) const
    {
        std::set<value_t> seen;
        bool has_default = false;
        for (const case_choice &c : s.cases) {
            if (c.is_others) {
                has_default = true;
                continue;
            }
            for (const expr *label : c.values) {
                std::optional<value_t> value = constant_of(*label);
                if (label->kind == expr_kind::NAME) {
                    auto it = constants_.find(label->text);
                    value = it != constants_.end() ? std::optional(it->second) : std::nullopt;
                }
                if (!value || !seen.insert(*value).second) {
                    return false;
                }
            }
        }
        int width = s.selector->width;
        bool is_full = width > 0 && width <= 16 && seen.size() == (value_t{1} << width);
        return (has_default || is_full) && seen.size() >= 2;
    }

    std::map<std::string_view, value_t> constants_;
};

} // namespace

void upgrade_for_systemverilog(module &m, hb::common::arena &arena)
{
    enum_finder(m, arena).run();
    unique_marker(m).region_of(m);
}

} // namespace hb::ir
