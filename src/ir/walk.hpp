// walk.hpp - visits the statements and expressions of the IR.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <span>

#include "ir/ir.hpp"

namespace hb::ir
{

// Calls 'fn' for each expression directly under 'e'.
template <typename Fn> void for_each_child(const expr &e, const Fn &fn)
{
    for (const expr *child :
         {e.a, e.b, e.c, e.slice_hi_expr, e.slice_lo_expr, e.indexed_width_expr}) {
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

// Calls 'fn' for every statement, however deeply nested.
template <typename Fn> void for_each_stmt(std::span<stmt *const> body, const Fn &fn)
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

} // namespace hb::ir
