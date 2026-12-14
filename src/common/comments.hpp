// comments.hpp - a source file's comments, by line, so output can carry them over.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <set>
#include <string>

namespace hb::common
{

struct comment_table {
    std::map<int, std::string> own;      // comments on lines holding nothing else
    std::map<int, std::string> trailing; // comments after code
    std::set<int> code;                  // lines holding a token
};

} // namespace hb::common
