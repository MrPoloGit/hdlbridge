// source_manager.hpp - owns loaded input file text.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::common
{

// `text` without a leading UTF-8 byte-order mark, which some Windows editors write.
std::string_view without_bom(std::string_view text);

// Owns the full text of every input file so parsers and diagnostics can
// hold string_views into it instead of copying.
class source_manager
{
  public:
    struct file_id {
        std::size_t index = 0;
    };

    [[nodiscard]] std::optional<file_id> load(const std::string &path);

    std::string_view text(file_id id) const;
    const std::string &path(file_id id) const;

    // 1-based line and column for a byte offset into the file's text.
    std::pair<int, int> line_column(file_id id, std::size_t offset) const;

  private:
    struct file {
        std::string path;
        std::string text;
    };

    std::vector<file> files_;
};

} // namespace hb::common
