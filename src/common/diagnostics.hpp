// diagnostics.hpp - error, warning and note reporting.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace hb::common
{

enum class severity {
    note,
    warning,
    error,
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

    void report(severity level, source_location loc, std::string message,
                std::string_view code = {});

    bool has_errors() const { return error_count_ > 0; }
    std::size_t error_count() const { return error_count_; }
    const std::vector<diagnostic> &diagnostics() const { return diagnostics_; }

  private:
    bool is_disabled(std::string_view code) const;
    bool is_promoted(std::string_view code) const;

    std::vector<diagnostic> diagnostics_;
    std::vector<std::string> disabled_codes_;
    std::vector<std::string> promoted_codes_;
    std::size_t error_count_ = 0;
    bool strict_ = false;
    bool no_fatal_warnings_ = false;
};

std::string format(const diagnostic &d);

} // namespace hb::common
