// intern.hpp - deduplicated, stably-addressed identifier text.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>
#include <unordered_map>

#include "common/arena.hpp"

namespace hb::common
{

// The same spelling always returns the same view, so interned identifiers
// can be compared by address instead of by content.
class intern_table
{
  public:
    std::string_view intern(std::string_view text);

  private:
    arena arena_;
    std::unordered_map<std::string_view, std::string_view> table_;
};

} // namespace hb::common
