// checked.hpp - integer arithmetic that reports overflow, on every compiler.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <limits>
#include <optional>

namespace hb::common
{

inline std::optional<long long> checked_add(long long a, long long b)
{
    using limits = std::numeric_limits<long long>;
    if ((b > 0 && a > limits::max() - b) || (b < 0 && a < limits::min() - b)) {
        return std::nullopt;
    }
    return a + b;
}

inline std::optional<long long> checked_sub(long long a, long long b)
{
    using limits = std::numeric_limits<long long>;
    if ((b < 0 && a > limits::max() + b) || (b > 0 && a < limits::min() + b)) {
        return std::nullopt;
    }
    return a - b;
}

inline std::optional<long long> checked_mul(long long a, long long b)
{
    using limits = std::numeric_limits<long long>;
    bool overflows = false;
    if (a > 0) {
        overflows = b > 0 ? a > limits::max() / b : b < limits::min() / a;
    } else if (a < 0) {
        overflows = b > 0 ? a < limits::min() / b : b < limits::max() / a;
    }
    if (overflows) {
        return std::nullopt;
    }
    return a * b;
}

} // namespace hb::common
