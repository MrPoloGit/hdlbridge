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

void diagnostic_engine::report(severity level, source_location loc, std::string message,
                               std::string_view code)
{
    if (level == severity::WARNING && is_disabled(code)) {
        return;
    }
    if (level == severity::WARNING && !no_fatal_warnings_ && (strict_ || is_promoted(code))) {
        level = severity::ERROR;
    }
    if (level == severity::ERROR) {
        ++error_count_;
    }
    diagnostics_.push_back(
        diagnostic{level, std::string(code), std::move(loc), std::move(message)});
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
