// diagnostics.cpp - error, warning and note reporting.
// SPDX-License-Identifier: Apache-2.0
#include "common/diagnostics.hpp"

#include <algorithm>
#include <format>

namespace hb::common
{

void diagnostic_engine::disable(std::string_view code) { disabled_codes_.emplace_back(code); }

void diagnostic_engine::enable(std::string_view code)
{
    std::erase(disabled_codes_, std::string(code));
}

void diagnostic_engine::promote_to_error(std::string_view code)
{
    promoted_codes_.emplace_back(code);
}

bool diagnostic_engine::is_disabled(std::string_view code) const
{
    return std::find(disabled_codes_.begin(), disabled_codes_.end(), code) != disabled_codes_.end();
}

bool diagnostic_engine::is_promoted(std::string_view code) const
{
    return std::find(promoted_codes_.begin(), promoted_codes_.end(), code) != promoted_codes_.end();
}

namespace
{

// '*' is any run of characters, '?' any one.
bool glob_matches(std::string_view pattern, std::string_view text)
{
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = t;
        } else if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++resume;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}

// The whole path, or its end from a directory on: 'rtl/a.v' is '/home/me/rtl/a.v'.
bool path_matches(std::string pattern, std::string path)
{
    std::ranges::replace(pattern, '\\', '/');
    std::ranges::replace(path, '\\', '/');
    for (std::size_t from = 0;;) {
        if (glob_matches(pattern, std::string_view(path).substr(from))) {
            return true;
        }
        std::size_t slash = path.find('/', from);
        if (slash == std::string::npos) {
            return false;
        }
        from = slash + 1;
    }
}

} // namespace

bool diagnostic_engine::is_suppressed(std::string_view code, const source_location &loc) const
{
    return std::ranges::any_of(suppressions_, [&](const suppression &off) {
        bool is_in_lines =
            off.first_line == 0 || (loc.line >= off.first_line && loc.line <= off.last_line);
        return off.code == code && is_in_lines &&
               (off.file_glob.empty() || path_matches(off.file_glob, loc.file));
    });
}

void diagnostic_engine::report(severity level, source_location loc, std::string message,
                               std::string_view code)
{
    if (level == severity::WARNING && (is_disabled(code) || is_suppressed(code, loc))) {
        return;
    }
    if (level == severity::WARNING && !no_fatal_warnings_ && (strict_ || is_promoted(code))) {
        level = severity::ERROR;
    }
    // Counted even when repeated: callers compare the count to tell whether a step failed.
    if (level == severity::ERROR) {
        ++error_count_;
    }
    diagnostic made{level, std::string(code), std::move(loc), std::move(message)};
    if (said_.insert(format(made)).second) {
        diagnostics_.push_back(std::move(made));
    }
}

namespace
{

std::string_view level_text(severity level)
{
    switch (level) {
    case severity::NOTE:
        return "note";
    case severity::WARNING:
        return "warning";
    case severity::ERROR:
        return "error";
    }
    return "error";
}

} // namespace

std::string format(const diagnostic &d)
{
    std::string prefix = d.loc.file.empty()
                             ? std::string{}
                             : std::format("{}:{}:{}: ", d.loc.file, d.loc.line, d.loc.column);
    std::string code_suffix = d.code.empty() ? std::string{} : std::format(" [{}]", d.code);
    return std::format("{}{}: {}{}", prefix, level_text(d.level), d.message, code_suffix);
}

} // namespace hb::common
