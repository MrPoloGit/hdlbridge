// const_eval.hpp - conversion-time evaluation of VHDL constant expressions.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "vhdl/ast.hpp"
#include "vhdl/lower.hpp"

namespace hb::vhdl
{

// User functions callable from a constant expression, keyed by lowercase name.
using function_table = std::unordered_map<std::string, const function_decl *>;

// Known constants, read in place: a table, a lookup function, or both, plus a writable top layer
// for function locals. Replaces copying whole tables for every fold.
class constant_view
{
  public:
    using lookup_fn = std::function<std::optional<long long>(const std::string &)>;

    constant_view() = default;
    constant_view(const constant_table &base) : base_(&base) {} // NOLINT: a table is a view
    explicit constant_view(lookup_fn lookup) : lookup_(std::move(lookup)) {}

    std::optional<long long> get(const std::string &name) const;
    void set(const std::string &name, long long value);
    void hide(const std::string &name); // a local with no known value hides an outer name

  private:
    const constant_table *base_ = nullptr;
    lookup_fn lookup_;
    constant_table own_;
    std::unordered_set<std::string> hidden_;
};

// What folding may consult besides named constants. `unconstrained_names` is non-null only
// inside a function specialization, where '<name>'length/'high/'low use `unconstrained_width`.
struct const_eval_context {
    const std::vector<std::string> *unconstrained_names = nullptr;
    int unconstrained_width = 0;
    const function_table *functions = nullptr;
    // '<name>'<attribute>' of a declared signal; both names lowercase.
    std::function<std::optional<long long>(const std::string &, const std::string &)> bounds;
    // The same of a longer prefix, such as a record's field.
    std::function<std::optional<long long>(const expr &, const std::string &)> prefix_bounds;
};

// Folds an integer or boolean (as 0/1) expression, calling integer-valued user functions
// found in `context`. Returns nullopt for anything not known at conversion time.
std::optional<long long> fold_const_expr(const expr &e, const constant_view &known,
                                         const const_eval_context &context = {});

// A decimal literal's text, underscores allowed, as an int.
int parse_int_literal(std::string_view spelling);

} // namespace hb::vhdl
