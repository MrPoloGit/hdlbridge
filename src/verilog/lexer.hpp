// lexer.hpp - Verilog-2005 and SystemVerilog tokens, one file at a time.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>
#include <vector>

#include "common/comments.hpp"
#include "common/diagnostics.hpp"

namespace hb::verilog
{

enum class token_kind {
    END,
    IDENTIFIER,
    SYSTEM_NAME,  // $signed, $display
    NUMBER,       // decimal digits
    BASED_NUMBER, // 'h1F, 'sd3: the size before it is a separate NUMBER; SV's '0, '1, 'x, 'z too
    STRING,
    PUNCT,
    DIRECTIVE, // `define, or a macro use
};

struct token {
    token_kind kind = token_kind::END;
    std::string_view text; // escaped identifiers without '\', strings without quotes
    std::string_view file;
    int line = 0;
    int column = 0;
    int logical_line = 0; // counts only newlines that aren't escaped by '\'
    bool is_escaped = false;
    bool has_space_before = false;
    bool is_full_case = false; // an attribute "(* full_case *)" comes just before
    bool is_sv = false;        // from a .sv or .svh file, where SystemVerilog words are reserved
};

// Splits `text` into tokens, ending with an END token. Comments go to `comments` when given;
// attributes "(* .. *)" are skipped.
std::vector<token> tokenize(std::string_view text, std::string_view file,
                            hb::common::diagnostic_engine &diagnostics,
                            hb::common::comment_table *comments);

} // namespace hb::verilog
