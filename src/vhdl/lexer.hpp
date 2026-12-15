// lexer.hpp - VHDL lexical analysis.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "common/comments.hpp"
#include "common/diagnostics.hpp"
#include "vhdl/token.hpp"

namespace hb::vhdl
{

// Scans one file's text into tokens: case-insensitive keywords, identifier spelling kept as
// written, extended identifiers (\..\), line and block comments, and VHDL-93 plus common
// VHDL-2008 RTL literals (docs/PLAN.md section 1). `text` must outlive the lexer and its tokens.
class lexer
{
  public:
    lexer(std::string_view text, std::string file_name, hb::common::diagnostic_engine &diagnostics,
          hb::common::comment_table *comments = nullptr);

    // Returns the next token. Keeps returning end_of_file once the text
    // is exhausted.
    token next();

  private:
    char peek(std::size_t ahead = 0) const;
    char advance();
    void skip_trivia();
    void record_comment(int line, std::string_view text);
    enum class synthesis_pragma : std::uint8_t { NONE, OFF, ON };
    synthesis_pragma skip_line_comment();
    void skip_untranslated_region(int start_line, int start_column);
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
    hb::common::comment_table *comments_;
};

} // namespace hb::vhdl
