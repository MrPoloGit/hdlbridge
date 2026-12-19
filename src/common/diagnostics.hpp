// diagnostics.hpp - error, warning and note reporting.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hb::common
{

enum class severity {
    NOTE,
    WARNING,
    ERROR,
};

struct source_location {
    std::string file;
    int line = 0;
    int column = 0;
};

struct diagnostic {
    severity level;
    std::string code; // e.g. "WIDTH"; empty for plain errors and notes
    source_location loc;
    std::string message;
};

// A control file's 'warn_off': one code, maybe only in some files or lines.
struct suppression {
    std::string code;
    std::string file_glob; // '*' and '?'; empty: any file
    int first_line = 0;    // 0: any line
    int last_line = 0;
};

// Collects diagnostics and applies -Wno-/-Werror-/-Wwarn-/--strict policy
// (plan.md section 6) before they are reported.
class diagnostic_engine
{
  public:
    void set_strict(bool strict) { strict_ = strict; }
    void set_no_fatal_warnings(bool value) { no_fatal_warnings_ = value; }
    void disable(std::string_view code);
    void enable(std::string_view code);
    void promote_to_error(std::string_view code);
    void suppress(suppression off) { suppressions_.push_back(std::move(off)); }

    void report(severity level, source_location loc, std::string message,
                std::string_view code = {});

    bool has_errors() const { return error_count_ > 0; }
    std::size_t error_count() const { return error_count_; }
    const std::vector<diagnostic> &diagnostics() const { return diagnostics_; }

  private:
    bool is_disabled(std::string_view code) const;
    bool is_promoted(std::string_view code) const;
    bool is_suppressed(std::string_view code, const source_location &loc) const;

    std::vector<diagnostic> diagnostics_;
    std::unordered_set<std::string> said_; // each diagnostic is listed once
    std::vector<std::string> disabled_codes_;
    std::vector<std::string> promoted_codes_;
    std::vector<suppression> suppressions_;
    std::size_t error_count_ = 0;
    bool strict_ = false;
    bool no_fatal_warnings_ = false;
};

std::string format(const diagnostic &d);

} // namespace hb::common
