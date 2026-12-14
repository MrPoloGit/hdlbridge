// amount.hpp - a width, bound or count that may depend on parameters.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <string>

namespace hb::verilog
{

// `value` is what it comes to with the default parameters. `terms` maps each parameter (or each
// non-linear expression of them) to its factor, so two amounts can be compared for all values.
struct amount {
    long long value = 0;
    std::map<std::string, long long> terms;

    bool is_constant() const { return terms.empty(); }
    // Equal whatever the parameters are.
    bool is_same(const amount &other) const { return value == other.value && terms == other.terms; }
};

amount constant_amount(long long value);
amount add(const amount &a, const amount &b);
amount subtract(const amount &a, const amount &b);
amount scale(const amount &a, long long factor);

} // namespace hb::verilog
