// split_clocked.cpp - rewrites clocked processes into next-value logic and registers.
// SPDX-License-Identifier: Apache-2.0
#include "ir/split_clocked.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <unordered_map>
#include <unordered_set>

namespace hb::ir
{

namespace
{

using name_set = std::unordered_set<std::string>; // lowercase: VHDL names ignore case

std::string lower(std::string_view name)
{
    std::string out(name);
    for (char &c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

template <typename Fn> void for_each_child(const expr &e, Fn &&fn)
{
    for (const expr *child : {e.a, e.b, e.c, e.slice_hi_expr, e.slice_lo_expr}) {
        if (child) {
            fn(*child);
        }
    }
    for (const std::span<expr *> list : {e.args, e.keys}) {
        for (const expr *child : list) {
            if (child) {
                fn(*child);
            }
        }
    }
}

void names_in(const expr *e, name_set &out)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::name) {
        out.insert(lower(e->text));
    }
    for_each_child(*e, [&](const expr &child) { names_in(&child, out); });
}

// The signal or variable a deep assignment target belongs to, or null.
const expr *root_of(const expr *e)
{
    while (e && (e->kind == expr_kind::index || e->kind == expr_kind::slice ||
                 e->kind == expr_kind::field)) {
        e = e->a;
    }
    return e && e->kind == expr_kind::name ? e : nullptr;
}

std::string target_name(const stmt &s)
{
    if (!s.target_expr) {
        return lower(s.target);
    }
    const expr *root = root_of(s.target_expr);
    return root ? lower(root->text) : std::string();
}

bool writes_whole(const stmt &s)
{
    return !s.index && s.field.empty() &&
           (!s.target_expr || s.target_expr->kind == expr_kind::name);
}

// Calls 'fn' for every statement, however deeply nested.
template <typename Fn> void for_each_stmt(std::span<stmt *const> body, Fn &&fn)
{
    for (const stmt *s : body) {
        fn(*s);
        for (const if_branch &b : s->branches) {
            for_each_stmt(b.body, fn);
        }
        for (const case_choice &c : s->cases) {
            for_each_stmt(c.body, fn);
        }
        for_each_stmt(s->body, fn);
    }
}

// The names a statement's own expressions read; a target's root is written, not read.
void reads_of(const stmt &s, name_set &out)
{
    for (const expr *e : {s.index, s.value, s.selector, s.loop_first_expr, s.loop_last_expr}) {
        names_in(e, out);
    }
    for (const if_branch &b : s.branches) {
        names_in(b.condition, out);
    }
    for (const case_choice &c : s.cases) {
        for (const expr *value : c.values) {
            names_in(value, out);
        }
    }
    for (const expr *arg : s.assert_args) {
        names_in(arg, out);
    }
    for (const expr *e = s.target_expr; e && e->kind != expr_kind::name; e = e->a) {
        for (const expr *bound : {e->b, e->slice_hi_expr, e->slice_lo_expr}) {
            names_in(bound, out);
        }
    }
}

void names_used(std::span<stmt *const> body, name_set &out)
{
    for_each_stmt(body, [&](const stmt &s) {
        reads_of(s, out);
        if (s.kind == stmt_kind::assign) {
            out.insert(target_name(s));
        }
    });
}

// Walks 'body' tracking what is surely assigned, noting names read before that.
void find_early_reads(std::span<stmt *const> body, name_set &assigned, name_set &early)
{
    auto read = [&](const name_set &names) {
        for (const std::string &n : names) {
            if (!assigned.contains(n)) {
                early.insert(n);
            }
        }
    };
    for (const stmt *s : body) {
        name_set reads;
        reads_of(*s, reads);
        read(reads);
        if (s->kind == stmt_kind::assign) {
            if (writes_whole(*s)) {
                assigned.insert(target_name(*s));
            }
            continue;
        }
        // Only what every path assigns survives; a path that may be skipped adds nothing.
        std::vector<name_set> paths;
        bool complete = false;
        for (const if_branch &b : s->branches) {
            paths.push_back(assigned);
            find_early_reads(b.body, paths.back(), early);
            complete = complete || !b.condition;
        }
        for (const case_choice &c : s->cases) {
            paths.push_back(assigned);
            find_early_reads(c.body, paths.back(), early);
            complete = complete || c.is_others;
        }
        if (s->kind == stmt_kind::for_loop) {
            name_set inside = assigned;
            find_early_reads(s->body, inside, early);
        }
        if (!complete) {
            continue;
        }
        for (const std::string &n : paths.front()) {
            if (std::all_of(paths.begin(), paths.end(),
                            [&](const name_set &p) { return p.contains(n); })) {
                assigned.insert(n);
            }
        }
    }
}

bool same_expr(const expr *a, const expr *b)
{
    if (!a || !b) {
        return a == b;
    }
    if (a->kind != b->kind || a->text != b->text || a->uop != b->uop || a->bop != b->bop ||
        a->slice_hi != b->slice_hi || a->slice_lo != b->slice_lo ||
        a->args.size() != b->args.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a->args.size(); ++i) {
        if (!same_expr(a->args[i], b->args[i])) {
            return false;
        }
    }
    return same_expr(a->a, b->a) && same_expr(a->b, b->b) && same_expr(a->c, b->c) &&
           same_expr(a->slice_hi_expr, b->slice_hi_expr) &&
           same_expr(a->slice_lo_expr, b->slice_lo_expr);
}

bool same_target(const stmt &a, const stmt &b)
{
    return lower(a.target) == lower(b.target) && a.field == b.field &&
           same_expr(a.index, b.index) && same_expr(a.target_expr, b.target_expr);
}

// What one process's split needs to know.
struct plan {
    std::vector<std::string> order; // registered names, as first written
    name_set registers;             // signals: only writes move to '__next'
    name_set states;                // variables kept between clocks: reads move too
    name_set reset_variables;       // written by a reset branch
    std::unordered_map<std::string, std::vector<const stmt *>> writes; // by name, clocked part
};

class splitter
{
  public:
    splitter(module &m, hb::common::arena &arena) : module_(m), arena_(arena)
    {
        for (const port &p : m.ports) {
            taken_.insert(lower(p.name));
        }
        for (const generic &g : m.generics) {
            taken_.insert(lower(g.name));
            constants_.insert(lower(g.name));
        }
        for (const function &f : m.functions) {
            taken_.insert(lower(f.name));
        }
        for (const enum_type &e : m.enum_types) {
            for (std::string_view literal : e.literals) {
                taken_.insert(lower(literal));
                constants_.insert(lower(literal));
            }
        }
        collect_taken(m);
    }

    std::vector<std::string> run()
    {
        visit(module_);
        return std::move(kept_);
    }

  private:
    module &module_;
    hb::common::arena &arena_;
    name_set taken_;
    name_set constants_; // generics, localparams and genvars in scope
    std::vector<const region *> scope_;
    std::vector<std::string> kept_;

    void collect_taken(const region &r)
    {
        for (const signal &s : r.signals) {
            taken_.insert(lower(s.name));
        }
        for (const localparam &p : r.localparams) {
            taken_.insert(lower(p.name));
        }
        for (const instance &i : r.instances) {
            taken_.insert(lower(i.label));
        }
        for (const process &p : r.processes) {
            for (const signal &s : p.locals) {
                taken_.insert(lower(s.name));
            }
        }
        for (const generate *g : r.generates) {
            taken_.insert(lower(g->label));
            taken_.insert(lower(g->genvar));
            for (const generate_arm &arm : g->arms) {
                collect_taken(arm.body);
            }
        }
    }

    void visit(region &r)
    {
        scope_.push_back(&r);
        name_set outer_constants = constants_;
        for (const localparam &p : r.localparams) {
            constants_.insert(lower(p.name));
        }

        std::vector<process> processes;
        std::vector<signal> signals(r.signals.begin(), r.signals.end());
        for (const process &p : r.processes) {
            split(r, p, processes, signals);
        }
        r.processes = hb::common::make_array<process>(arena_, processes);
        r.signals = hb::common::make_array<signal>(arena_, signals);

        for (generate *g : r.generates) {
            name_set here = constants_;
            if (!g->genvar.empty()) {
                constants_.insert(lower(g->genvar));
            }
            for (generate_arm &arm : g->arms) {
                visit(arm.body);
            }
            constants_ = std::move(here);
        }
        constants_ = std::move(outer_constants);
        scope_.pop_back();
    }

    const type *declared_type(const process &p, const std::string &name) const
    {
        for (const signal &s : p.locals) {
            if (lower(s.name) == name) {
                return &s.kind;
            }
        }
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            for (const signal &s : (*it)->signals) {
                if (lower(s.name) == name) {
                    return &s.kind;
                }
            }
        }
        for (const port &port : module_.ports) {
            if (lower(port.name) == name) {
                return &port.kind;
            }
        }
        return nullptr;
    }

    // True when anything in 'r' other than 'self' uses 'name'.
    bool used_elsewhere(const region &r, const process &self, const std::string &name) const
    {
        name_set used;
        for (const process &p : r.processes) {
            if (&p != &self) {
                names_used(p.body, used);
            }
        }
        for (const concurrent_assign &a : r.assigns) {
            for (const expr *e : {a.index, a.value, a.target_expr}) {
                names_in(e, used);
            }
            used.insert(lower(a.target));
        }
        for (const instance &i : r.instances) {
            for (const std::span<connection> list : {i.generics, i.ports}) {
                for (const connection &c : list) {
                    names_in(c.actual, used);
                }
            }
        }
        if (used.contains(name)) {
            return true;
        }
        for (const generate *g : r.generates) {
            for (const generate_arm &arm : g->arms) {
                if (used_elsewhere(arm.body, self, name)) {
                    return true;
                }
            }
        }
        return false;
    }

    // True when an assignment target picks the same bits on every clock.
    bool fixed_target(const stmt &s) const
    {
        auto fixed = [&](const expr *e) {
            name_set names;
            names_in(e, names);
            return std::all_of(names.begin(), names.end(),
                               [&](const std::string &n) { return constants_.contains(n); });
        };
        if (!fixed(s.index)) {
            return false;
        }
        for (const expr *e = s.target_expr; e && e->kind != expr_kind::name; e = e->a) {
            if (!fixed(e->b) || !fixed(e->slice_hi_expr) || !fixed(e->slice_lo_expr)) {
                return false;
            }
        }
        return true;
    }

    // Fills 'out', or returns why this process has to stay whole.
    std::string make_plan(const region &r, const process &p, std::span<stmt *const> clocked,
                          std::span<const if_branch> resets, plan &out) const
    {
        name_set variables;
        std::string why;
        for_each_stmt(clocked, [&](const stmt &s) {
            if (s.kind == stmt_kind::assert_stmt) {
                why = "moving its assertion would change when it fires";
            }
            if (s.kind != stmt_kind::assign) {
                return;
            }
            std::string name = target_name(s);
            const type *t = declared_type(p, name);
            if (!t) {
                why = "it has an assignment target that can't be followed";
                return;
            }
            if (t->array_depth > 0) {
                why = std::format("it writes the memory '{}'", name);
            }
            if (s.is_variable) {
                variables.insert(name);
            } else if (!fixed_target(s)) {
                why = std::format("which part of '{}' it writes changes at run time", name);
            }
            std::vector<const stmt *> &writes = out.writes[name];
            if (writes.empty()) {
                out.order.push_back(name);
            }
            writes.push_back(&s);
        });
        if (!why.empty()) {
            return why;
        }

        name_set reset_reads;
        for (const if_branch &b : resets) {
            names_in(b.condition, reset_reads);
            for_each_stmt(b.body, [&](const stmt &s) {
                reads_of(s, reset_reads);
                if (s.kind == stmt_kind::assign && s.is_variable) {
                    out.reset_variables.insert(target_name(s));
                }
            });
        }
        for (const std::string &name : out.reset_variables) {
            if (reset_reads.contains(name)) {
                return std::format("its reset both writes and reads the variable '{}'", name);
            }
        }

        name_set assigned;
        name_set early;
        find_early_reads(clocked, assigned, early);
        for (const std::string &name : out.order) {
            if (!variables.contains(name)) {
                out.registers.insert(name);
                continue;
            }
            auto is_named = [&](const signal &s) { return lower(s.name) == name; };
            bool local = std::any_of(p.locals.begin(), p.locals.end(), is_named);
            if (!local && (std::none_of(r.signals.begin(), r.signals.end(), is_named) ||
                           used_elsewhere(r, p, name))) {
                return std::format("the variable '{}' is shared", name);
            }
            // A variable assigned on every path before any read holds nothing between clocks.
            if (!assigned.contains(name) || early.contains(name) || reset_reads.contains(name) ||
                out.reset_variables.contains(name)) {
                if (local) {
                    return std::format("'{}' is a register under a name used elsewhere", name);
                }
                out.states.insert(name);
            }
        }
        return {};
    }

    std::string_view copy(const std::string &text)
    {
        char *data = arena_.allocate_bytes(text.size(), 1);
        std::memcpy(data, text.data(), text.size());
        return {data, text.size()};
    }

    std::string_view next_name(std::string_view name)
    {
        std::string next = std::format("{}__next", name);
        for (int i = 2; taken_.contains(lower(next)); ++i) {
            next = std::format("{}__next{}", name, i);
        }
        taken_.insert(lower(next));
        return copy(next);
    }

    using renames = std::unordered_map<std::string, std::string_view>;

    expr *clone(const expr *e, const renames &reads)
    {
        if (!e) {
            return nullptr;
        }
        expr *out = arena_.make<expr>(*e);
        if (e->kind == expr_kind::name) {
            if (auto it = reads.find(lower(e->text)); it != reads.end()) {
                out->text = it->second;
            }
        }
        out->a = clone(e->a, reads);
        out->b = clone(e->b, reads);
        out->c = clone(e->c, reads);
        out->slice_hi_expr = clone(e->slice_hi_expr, reads);
        out->slice_lo_expr = clone(e->slice_lo_expr, reads);
        out->args = clone_list(e->args, reads);
        out->keys = clone_list(e->keys, reads);
        return out;
    }

    std::span<expr *> clone_list(std::span<expr *> list, const renames &reads)
    {
        std::vector<expr *> out;
        for (const expr *e : list) {
            out.push_back(clone(e, reads));
        }
        return hb::common::make_array<expr *>(arena_, out);
    }

    // A deep target with its root renamed; 'reads' applies to the index expressions.
    expr *retarget(const expr *e, std::string_view root, const renames &reads)
    {
        expr *out = arena_.make<expr>(*e);
        if (e->kind == expr_kind::name) {
            out->text = root;
            return out;
        }
        out->a = retarget(e->a, root, reads);
        out->b = clone(e->b, reads);
        out->slice_hi_expr = clone(e->slice_hi_expr, reads);
        out->slice_lo_expr = clone(e->slice_lo_expr, reads);
        return out;
    }

    // The combinational copy of 'body': writes go to 'targets', variable reads to 'reads'.
    std::span<stmt *> rewrite(std::span<stmt *const> body, const renames &targets,
                              const renames &reads)
    {
        std::vector<stmt *> out;
        for (const stmt *s : body) {
            stmt *n = arena_.make<stmt>(*s);
            if (s->kind == stmt_kind::assign) {
                auto it = targets.find(target_name(*s));
                if (it != targets.end()) {
                    n->target = it->second;
                }
                if (s->target_expr) {
                    std::string_view root =
                        it != targets.end() ? it->second : root_of(s->target_expr)->text;
                    n->target_expr = retarget(s->target_expr, root, reads);
                }
            }
            n->index = clone(s->index, reads);
            n->value = clone(s->value, reads);
            n->selector = clone(s->selector, reads);
            n->loop_first_expr = clone(s->loop_first_expr, reads);
            n->loop_last_expr = clone(s->loop_last_expr, reads);
            n->assert_args = clone_list(s->assert_args, reads);
            std::vector<if_branch> branches;
            for (const if_branch &b : s->branches) {
                branches.push_back(
                    {clone(b.condition, reads), rewrite(b.body, targets, reads), b.line});
            }
            n->branches = hb::common::make_array<if_branch>(arena_, branches);
            std::vector<case_choice> cases;
            for (const case_choice &c : s->cases) {
                cases.push_back({clone_list(c.values, reads), c.is_others,
                                 rewrite(c.body, targets, reads), c.line});
            }
            n->cases = hb::common::make_array<case_choice>(arena_, cases);
            n->body = rewrite(s->body, targets, reads);
            out.push_back(n);
        }
        return hb::common::make_array<stmt *>(arena_, out);
    }

    // A reset branch stays in the clocked block, so its variables load like registers there.
    std::span<stmt *> as_loads(std::span<stmt *const> body)
    {
        std::vector<stmt *> out;
        for (const stmt *s : body) {
            stmt *n = arena_.make<stmt>(*s);
            n->is_variable = false;
            std::vector<if_branch> branches;
            for (const if_branch &b : s->branches) {
                branches.push_back({b.condition, as_loads(b.body), b.line});
            }
            n->branches = hb::common::make_array<if_branch>(arena_, branches);
            std::vector<case_choice> cases;
            for (const case_choice &c : s->cases) {
                cases.push_back({c.values, c.is_others, as_loads(c.body), c.line});
            }
            n->cases = hb::common::make_array<case_choice>(arena_, cases);
            n->body = as_loads(s->body);
            out.push_back(n);
        }
        return hb::common::make_array<stmt *>(arena_, out);
    }

    expr *name_expr(std::string_view text)
    {
        expr *e = arena_.make<expr>();
        e->kind = expr_kind::name;
        e->text = text;
        return e;
    }

    stmt *assign(std::string_view target, expr *value)
    {
        stmt *s = arena_.make<stmt>();
        s->kind = stmt_kind::assign;
        s->target = target;
        s->value = value;
        return s;
    }

    // Loads the parts of 'name' the process writes, leaving other parts to their own drivers.
    void add_loads(const plan &pl, const std::string &name, std::string_view spelled,
                   std::string_view next, std::vector<stmt *> &out)
    {
        const std::vector<const stmt *> &writes = pl.writes.at(name);
        if (pl.states.contains(name) ||
            std::any_of(writes.begin(), writes.end(),
                        [](const stmt *s) { return writes_whole(*s); })) {
            out.push_back(assign(spelled, name_expr(next)));
            return;
        }
        std::vector<const stmt *> done;
        for (const stmt *s : writes) {
            if (std::any_of(done.begin(), done.end(),
                            [&](const stmt *d) { return same_target(*d, *s); })) {
                continue;
            }
            done.push_back(s);
            stmt *load = assign(s->target, nullptr);
            load->index = s->index;
            load->field = s->field;
            load->target_expr = s->target_expr;
            if (s->target_expr) {
                load->value = retarget(s->target_expr, next, {});
            } else {
                expr *part = arena_.make<expr>();
                part->kind = s->index ? expr_kind::index : expr_kind::field;
                part->a = name_expr(next);
                part->b = s->index;
                part->text = s->field;
                load->value = part;
            }
            out.push_back(load);
        }
    }

    void split(const region &r, const process &p, std::vector<process> &processes,
               std::vector<signal> &signals)
    {
        if (p.kind != process_kind::ff) {
            processes.push_back(p);
            return;
        }
        std::span<stmt *const> clocked = p.body;
        std::span<const if_branch> resets;
        if (!p.resets.empty()) {
            // Lowering wraps these as one 'if': a branch per reset, then the clocked part.
            std::span<const if_branch> branches = p.body.front()->branches;
            resets = branches.first(branches.size() - 1);
            clocked = branches.back().body;
        }
        plan pl;
        std::string why = make_plan(r, p, clocked, resets, pl);
        if (!why.empty()) {
            kept_.push_back(
                std::format("the process clocked by '{}' stays one 'always_ff': {}", p.clock, why));
        }
        if (!why.empty() || (pl.registers.empty() && pl.states.empty())) {
            processes.push_back(p);
            return;
        }

        renames targets;
        renames reads;
        std::vector<stmt *> defaults;
        std::vector<stmt *> loads;
        for (const std::string &name : pl.order) {
            if (!pl.registers.contains(name) && !pl.states.contains(name)) {
                continue; // a temporary stays as it is, assigned in the combinational block
            }
            type kind = *declared_type(p, name);
            std::string_view spelled = spelling(name);
            std::string_view next = next_name(spelled);
            signals.push_back(signal{next, kind, {}});
            targets[name] = next;
            if (pl.states.contains(name)) {
                reads[name] = next;
            }
            defaults.push_back(assign(next, name_expr(spelled)));
            add_loads(pl, name, spelled, next, loads);
        }

        process comb;
        comb.locals = p.locals;
        std::vector<stmt *> body = defaults;
        std::span<stmt *> rest = rewrite(clocked, targets, reads);
        body.insert(body.end(), rest.begin(), rest.end());
        comb.body = hb::common::make_array<stmt *>(arena_, body);
        processes.push_back(comb);

        process ff = p;
        ff.locals = {};
        if (resets.empty()) {
            ff.body = hb::common::make_array<stmt *>(arena_, loads);
        } else {
            std::vector<if_branch> branches;
            for (const if_branch &b : resets) {
                branches.push_back({b.condition, as_loads(b.body), b.line});
            }
            branches.push_back({nullptr, hb::common::make_array<stmt *>(arena_, loads),
                                p.body.front()->branches.back().line});
            stmt *chain = arena_.make<stmt>();
            chain->kind = stmt_kind::if_stmt;
            chain->line = p.body.front()->line;
            chain->branches = hb::common::make_array<if_branch>(arena_, branches);
            ff.body = hb::common::make_array<stmt *>(arena_, std::vector<stmt *>{chain});
        }
        processes.push_back(ff);
    }

    // The declaration's own spelling of a lowercase name.
    std::string_view spelling(const std::string &name) const
    {
        for (auto it = scope_.rbegin(); it != scope_.rend(); ++it) {
            for (const signal &s : (*it)->signals) {
                if (lower(s.name) == name) {
                    return s.name;
                }
            }
        }
        for (const port &p : module_.ports) {
            if (lower(p.name) == name) {
                return p.name;
            }
        }
        return {};
    }
};

} // namespace

std::vector<std::string> split_clocked_processes(module &m, hb::common::arena &arena)
{
    return splitter(m, arena).run();
}

} // namespace hb::ir
