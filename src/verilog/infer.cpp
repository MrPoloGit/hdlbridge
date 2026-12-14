// infer.cpp - which signals are used as numbers, so they can be declared 'unsigned'.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>

namespace hb::verilog
{

namespace
{

using hb::ir::binary_op;
using hb::ir::expr;
using hb::ir::expr_kind;

bool is_arithmetic(const expr &e)
{
    if (e.kind == expr_kind::unary) {
        return e.uop == hb::ir::unary_op::negate;
    }
    return e.kind == expr_kind::binary &&
           (e.bop == binary_op::add || e.bop == binary_op::sub || e.bop == binary_op::mul ||
            e.bop == binary_op::div || e.bop == binary_op::rem || e.bop == binary_op::shl ||
            e.bop == binary_op::shr);
}

class numbers
{
  public:
    // Marks the signals whose value `e` passes on to an operation that reads it as a number.
    void used(const expr *e)
    {
        if (!e) {
            return;
        }
        if (e->kind == expr_kind::name) {
            names_.insert(e->text);
        } else if (e->kind == expr_kind::resize || e->kind == expr_kind::slice) {
            used(e->a);
        } else if (e->kind == expr_kind::cond) {
            used(e->b);
            used(e->c);
        }
    }

    void scan(const expr *e)
    {
        if (!e) {
            return;
        }
        bool orders =
            e->kind == expr_kind::binary && (e->bop == binary_op::lt || e->bop == binary_op::lte ||
                                             e->bop == binary_op::gt || e->bop == binary_op::gte);
        if (is_arithmetic(*e) || orders) {
            used(e->a);
            if (e->kind == expr_kind::binary && e->bop != binary_op::shl &&
                e->bop != binary_op::shr) {
                used(e->b);
            }
        }
        if (e->kind == expr_kind::binary &&
            (e->bop == binary_op::shl || e->bop == binary_op::shr)) {
            used(e->b);
        }
        if (e->kind == expr_kind::index) {
            used(e->b);
        }
        for (const expr *child : {e->a, e->b, e->c, e->slice_hi_expr, e->slice_lo_expr}) {
            scan(child);
        }
        for (const expr *child : e->args) {
            scan(child);
        }
    }

    // An assignment of an arithmetic result marks its target too.
    void assigned(std::string_view target, const expr *select, const expr *value)
    {
        scan(value);
        scan(select);
        if (!select && value && is_arithmetic(*value)) {
            names_.insert(target);
        }
    }

    void scan(std::span<hb::ir::stmt *const> body)
    {
        for (const hb::ir::stmt *s : body) {
            if (s->kind == hb::ir::stmt_kind::assign) {
                assigned(s->target, s->target_expr, s->value);
            }
            scan(s->selector);
            for (const expr *arg : s->call_args) {
                scan(arg);
            }
            for (const hb::ir::if_branch &branch : s->branches) {
                scan(branch.condition);
                scan(branch.body);
            }
            for (const hb::ir::case_choice &choice : s->cases) {
                scan(choice.body);
            }
            scan(s->body);
        }
    }

    // A copy between a numeric signal and its variable or temporary makes both numeric.
    void spread(std::string_view target, const expr *select, const expr *value)
    {
        if (!select && value && value->kind == expr_kind::name) {
            if (names_.contains(value->text)) {
                names_.insert(target);
            } else if (names_.contains(target)) {
                names_.insert(value->text);
            }
        }
    }

    void spread(std::span<hb::ir::stmt *const> body)
    {
        for (const hb::ir::stmt *s : body) {
            if (s->kind == hb::ir::stmt_kind::assign) {
                spread(s->target, s->target_expr, s->value);
            }
            // An argument and its parameter must have one type, where the argument is a name.
            for (std::size_t i = 0; i < s->call_args.size(); ++i) {
                spread(s->called->params[i].name, nullptr, s->call_args[i]);
            }
            for (const hb::ir::if_branch &branch : s->branches) {
                spread(branch.body);
            }
            for (const hb::ir::case_choice &choice : s->cases) {
                spread(choice.body);
            }
            spread(s->body);
        }
    }

    void mark(std::span<hb::ir::param> params) const
    {
        for (hb::ir::param &p : params) {
            if (names_.contains(p.name) && p.kind.is_vector) {
                p.kind.is_numeric = true;
            }
        }
    }

    void mark(std::span<hb::ir::signal> signals) const
    {
        for (hb::ir::signal &s : signals) {
            if (names_.contains(s.name) && s.kind.array_depth == 0 && s.kind.is_vector) {
                s.kind.is_numeric = true;
            }
        }
    }

  private:
    std::set<std::string_view> names_;
};

void scan_region(numbers &found, const hb::ir::region &r)
{
    for (const hb::ir::concurrent_assign &a : r.assigns) {
        found.assigned(a.target, a.target_expr, a.value);
    }
    for (const hb::ir::process &p : r.processes) {
        found.scan(p.body);
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            scan_region(found, arm.body);
        }
    }
}

void spread_region(numbers &found, const hb::ir::region &r)
{
    for (const hb::ir::concurrent_assign &a : r.assigns) {
        found.spread(a.target, a.target_expr, a.value);
    }
    for (const hb::ir::process &p : r.processes) {
        found.spread(p.body);
    }
    for (const hb::ir::generate *g : r.generates) {
        for (const hb::ir::generate_arm &arm : g->arms) {
            spread_region(found, arm.body);
        }
    }
}

void mark_region(const numbers &found, hb::ir::region &r)
{
    found.mark(r.signals);
    for (hb::ir::process &p : r.processes) {
        found.mark(p.locals);
        for (hb::ir::procedure *made : p.procedures) {
            found.mark(made->params);
            found.mark(made->locals);
        }
    }
    for (hb::ir::generate *g : r.generates) {
        for (hb::ir::generate_arm &arm : g->arms) {
            mark_region(found, arm.body);
        }
    }
}

} // namespace

// Ports keep the type their declaration gives them.
void infer_numeric_types(hb::ir::module &m)
{
    numbers found;
    scan_region(found, m);
    for (int pass = 0; pass < 2; ++pass) {
        spread_region(found, m);
    }
    mark_region(found, m);
}

} // namespace hb::verilog
