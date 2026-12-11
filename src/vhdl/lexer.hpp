// lexer.hpp - VHDL lexical analysis.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>

#include "common/diagnostics.hpp"
#include "vhdl/token.hpp"

namespace hb::vhdl
{

// Scans one file's text into tokens. Handles case folding (keywords are
// matched case-insensitively; identifier spelling is kept as written),
// extended identifiers (\..\), line (--) and block (/* */) comments, and
// the VHDL-93 plus common VHDL-2008 RTL literal forms (see
// docs/PLAN.md section 1). `text` must outlive the lexer and every token
// it returns, since token spellings are views into it.
class lexer
{
  public:
    lexer(std::string_view text, std::string file_name, hb::common::diagnostic_engine &diagnostics);

    // Returns the next token. Keeps returning end_of_file once the text
    // is exhausted.
    token next();

  private:
    char peek(std::size_t ahead = 0) const;
    char advance();
    void skip_trivia();
    void skip_line_comment();
    void skip_block_comment(int start_line, int start_column);
    void scan_digit_run(bool extended);
    bool exponent_follows() const;

    token make_token(token_kind kind, std::size_t start, int start_line, int start_column);
    token lex_identifier_or_keyword();
    token lex_extended_identifier();
    token lex_number();
    token lex_string_literal();
    token lex_bit_string_literal(std::string_view prefix, std::size_t start, int start_line,
                                 int start_column);
    token lex_delimiter();
    token error_at(std::size_t start, int start_line, int start_column, std::string message);

    std::string_view text_;
    std::string file_name_;
    std::size_t pos_ = 0;
    int line_ = 1;
    int column_ = 1;
    hb::common::diagnostic_engine &diagnostics_;
};

} // namespace hb::vhdl
