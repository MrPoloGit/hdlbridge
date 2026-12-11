// intern.cpp - deduplicated, stably-addressed identifier text.
// SPDX-License-Identifier: Apache-2.0
#include "common/intern.hpp"

#include <cstring>

namespace hb::common
{

std::string_view intern_table::intern(std::string_view text)
{
    auto it = table_.find(text);
    if (it != table_.end()) {
        return it->second;
    }
    char *copy = arena_.allocate_bytes(text.size(), alignof(char));
    if (!text.empty()) {
        std::memcpy(copy, text.data(), text.size());
    }
    std::string_view owned(copy, text.size());
    table_.emplace(owned, owned);
    return owned;
}

} // namespace hb::common
