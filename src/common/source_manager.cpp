// source_manager.cpp - owns loaded input file text.
// SPDX-License-Identifier: Apache-2.0
#include "common/source_manager.hpp"

#include <fstream>
#include <sstream>

namespace hb::common
{

std::string_view without_bom(std::string_view text)
{
    constexpr std::string_view mark = "\xEF\xBB\xBF";
    return text.starts_with(mark) ? text.substr(mark.size()) : text;
}

std::optional<source_manager::file_id> source_manager::load(const std::string &path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();

    file_id id{files_.size()};
    files_.push_back(file{path, std::string(without_bom(buffer.str()))});
    return id;
}

std::string_view source_manager::text(file_id id) const { return files_[id.index].text; }

const std::string &source_manager::path(file_id id) const { return files_[id.index].path; }

std::pair<int, int> source_manager::line_column(file_id id, std::size_t offset) const
{
    const std::string &text = files_[id.index].text;
    int line = 1;
    std::size_t line_start = 0;
    for (std::size_t i = 0; i < offset && i < text.size(); ++i) {
        if (text[i] == '\n') {
            ++line;
            line_start = i + 1;
        }
    }
    int column = static_cast<int>(offset - line_start) + 1;
    return {line, column};
}

} // namespace hb::common
