// amount.cpp - linear arithmetic on amounts.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/amount.hpp"

namespace hb::verilog
{

amount constant_amount(long long value)
{
    amount a;
    a.value = value;
    return a;
}

amount scale(const amount &a, long long factor)
{
    amount result;
    result.value = a.value * factor;
    for (const auto &[name, coefficient] : a.terms) {
        if (coefficient * factor != 0) {
            result.terms[name] = coefficient * factor;
        }
    }
    return result;
}

amount add(const amount &a, const amount &b)
{
    amount result = a;
    result.value += b.value;
    for (const auto &[name, coefficient] : b.terms) {
        result.terms[name] += coefficient;
        if (result.terms[name] == 0) {
            result.terms.erase(name);
        }
    }
    return result;
}

amount subtract(const amount &a, const amount &b) { return add(a, scale(b, -1)); }

} // namespace hb::verilog
