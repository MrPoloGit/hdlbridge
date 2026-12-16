// lexer.cpp - Verilog-2005 and SystemVerilog tokens.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lexer.hpp"

#include <array>
#include <string>

namespace hb::verilog
{

namespace
{

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_name_char(char c) { return is_letter(c) || is_digit(c) || c == '$'; }
bool is_based_digit(char c)
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == 'x' ||
           c == 'X' || c == 'z' || c == 'Z' || c == '?' || c == '_';
}

bool is_fill_digit(char c) { return std::string_view("01xXzZ").find(c) != std::string_view::npos; }

// Longest first, so the first match wins.
constexpr std::array<std::string_view, 35> long_punctuation = {
    "<<<=", ">>>=", "<<<", ">>>", "===", "!==", "<<=", ">>=", "==", "!=", "<=", ">=",
    "&&",   "||",   "<<",  ">>",  "**",  "~&",  "~|",  "~^",  "^~", "+:", "-:", "->",
    "+=",   "-=",   "*=",  "/=",  "%=",  "&=",  "|=",  "^=",  "++", "--", "::"};

class scanner
{
  public:
    scanner(std::string_view text, std::string_view file,
            hb::common::diagnostic_engine &diagnostics, hb::common::comment_table *comments)
        : text_(text), file_(file), diagnostics_(diagnostics), comments_(comments),
          is_sv_(file.ends_with(".sv") || file.ends_with(".svh"))
    {
    }

    std::vector<token> run()
    {
        while (skip_blank()) {
            read_token();
        }
        add(token_kind::END, pos_, 0);
        return std::move(tokens_);
    }

  private:
    char peek(std::size_t ahead = 0) const
    {
        return pos_ + ahead < text_.size() ? text_[pos_ + ahead] : '\0';
    }

    void advance()
    {
        if (text_[pos_] == '\n') {
            ++line_;
            ++logical_line_;
            line_start_ = pos_ + 1;
        }
        ++pos_;
    }

    void error(std::string message)
    {
        diagnostics_.report(hb::common::severity::ERROR,
                            {std::string(file_), line_, static_cast<int>(pos_ - line_start_) + 1},
                            std::move(message));
    }

    // Skips whitespace, comments, attributes and line continuations. False at the end.
    bool skip_blank()
    {
        space_before_ = false;
        while (pos_ < text_.size()) {
            char c = peek();
            if (is_space(c)) {
                advance();
            } else if (c == '\\' && (peek(1) == '\n' || (peek(1) == '\r' && peek(2) == '\n'))) {
                pos_ += peek(1) == '\n' ? 2U : 3U;
                ++line_;
                line_start_ = pos_;
            } else if (c == '/' && peek(1) == '/') {
                line_comment();
            } else if (c == '/' && peek(1) == '*') {
                block_comment();
            } else if (c == '(' && peek(1) == '*' && is_attribute()) {
                skip_attribute();
            } else {
                return true;
            }
            space_before_ = true;
        }
        return false;
    }

    void record_comment(int line, std::string_view body)
    {
        if (!comments_) {
            return;
        }
        while (!body.empty() && is_space(body.back())) {
            body.remove_suffix(1);
        }
        auto &table = comments_->code.contains(line) ? comments_->trailing : comments_->own;
        std::string &slot = table[line];
        slot += slot.empty() ? "" : "\n";
        slot += body;
    }

    void line_comment()
    {
        std::size_t start = pos_ + 2;
        while (pos_ < text_.size() && peek() != '\n') {
            ++pos_;
        }
        record_comment(line_, text_.substr(start, pos_ - start));
    }

    void block_comment()
    {
        int line = line_;
        pos_ += 2;
        std::size_t start = pos_;
        while (pos_ < text_.size() && (peek() != '*' || peek(1) != '/')) {
            advance();
        }
        std::string_view body = text_.substr(start, pos_ - start);
        if (pos_ >= text_.size()) {
            error("this comment is never closed");
            return;
        }
        pos_ += 2;
        for (std::size_t from = 0; from <= body.size();) {
            std::size_t end = body.find('\n', from);
            end = end == std::string_view::npos ? body.size() : end;
            record_comment(line++, body.substr(from, end - from));
            from = end + 1;
        }
    }

    // "(*" opens an attribute unless it is the sensitivity list "(*)".
    bool is_attribute() const
    {
        std::size_t i = pos_ + 2;
        while (i < text_.size() && is_space(text_[i])) {
            ++i;
        }
        return i < text_.size() && text_[i] != ')';
    }

    void skip_attribute()
    {
        std::size_t start = pos_;
        pos_ += 2;
        while (pos_ < text_.size() && (peek() != '*' || peek(1) != ')')) {
            advance();
        }
        std::string_view body = text_.substr(start, pos_ - start);
        is_full_case_ = is_full_case_ || body.find("full_case") != std::string_view::npos;
        if (body.find("parallel_case") != std::string_view::npos) {
            diagnostics_.report(hb::common::severity::WARNING, {std::string(file_), line_, 1},
                                "parallel_case is ignored: the case keeps the priority a "
                                "simulation gives it",
                                "ATTRIBUTE");
        }
        pos_ = pos_ < text_.size() ? pos_ + 2 : pos_;
    }

    void add(token_kind kind, std::size_t start, std::size_t length, bool escaped = false)
    {
        token t;
        t.kind = kind;
        t.text = text_.substr(start, length);
        t.file = file_;
        t.line = line_;
        t.column = static_cast<int>(start - line_start_) + 1;
        t.logical_line = logical_line_;
        t.is_escaped = escaped;
        t.has_space_before = space_before_;
        t.is_full_case = is_full_case_;
        t.is_sv = is_sv_;
        is_full_case_ = false;
        tokens_.push_back(t);
        if (comments_ && kind != token_kind::END) {
            comments_->code.insert(line_);
        }
    }

    void take_while(bool (*wanted)(char))
    {
        while (pos_ < text_.size() && wanted(peek())) {
            ++pos_;
        }
    }

    void read_token()
    {
        std::size_t start = pos_;
        char c = peek();
        if (is_letter(c)) {
            take_while(is_name_char);
            add(token_kind::IDENTIFIER, start, pos_ - start);
        } else if (c == '\\') {
            ++pos_;
            while (pos_ < text_.size() && !is_space(peek())) {
                ++pos_;
            }
            add(token_kind::IDENTIFIER, start + 1, pos_ - start - 1, true);
        } else if ((c == '$' || c == '`') && is_letter(peek(1))) {
            ++pos_;
            take_while(is_name_char);
            add(c == '$' ? token_kind::SYSTEM_NAME : token_kind::DIRECTIVE, start + 1,
                pos_ - start - 1);
        } else if (is_digit(c)) {
            take_while([](char d) { return is_digit(d) || d == '_'; });
            add(token_kind::NUMBER, start, pos_ - start);
        } else if (is_sv_ && c == '\'' && (peek(1) == '{' || peek(1) == '(')) {
            ++pos_; // the quote of a cast or an assignment pattern
            add(token_kind::PUNCT, start, 1);
        } else if (is_sv_ && c == '\'' && is_fill_digit(peek(1)) && !is_name_char(peek(2))) {
            pos_ += 2;
            add(token_kind::BASED_NUMBER, start, 2);
        } else if (is_sv_ && c == '`' && (peek(1) == '"' || peek(1) == '`')) {
            pos_ += 2; // macro quoting, meaningful only inside a `define
            add(token_kind::DIRECTIVE, start + 1, 1);
        } else if (c == '\'') {
            based_number();
        } else if (c == '"') {
            string_literal();
        } else {
            punctuation();
        }
    }

    void based_number()
    {
        std::size_t start = pos_;
        ++pos_;
        if (peek() == 's' || peek() == 'S') {
            ++pos_;
        }
        char base = static_cast<char>(peek() | 0x20);
        if (base != 'b' && base != 'o' && base != 'd' && base != 'h') {
            error("expected a base (b, o, d or h) after the quote");
            return;
        }
        ++pos_;
        while (peek() == ' ' || peek() == '\t') {
            ++pos_;
        }
        take_while(is_based_digit);
        add(token_kind::BASED_NUMBER, start, pos_ - start);
    }

    void string_literal()
    {
        std::size_t start = ++pos_;
        while (pos_ < text_.size() && peek() != '"' && peek() != '\n') {
            pos_ += peek() == '\\' && peek(1) != '\0' ? 2U : 1U;
        }
        if (peek() != '"') {
            error("this string is never closed");
            return;
        }
        add(token_kind::STRING, start, pos_ - start);
        ++pos_;
    }

    void punctuation()
    {
        std::size_t start = pos_;
        for (std::string_view candidate : long_punctuation) {
            if (text_.substr(pos_).starts_with(candidate)) {
                pos_ += candidate.size();
                add(token_kind::PUNCT, start, candidate.size());
                return;
            }
        }
        if (std::string_view("()[]{};:,.?=+-*/%&|^~!<>@#").find(peek()) == std::string_view::npos) {
            error("unexpected character");
            ++pos_;
            return;
        }
        ++pos_;
        add(token_kind::PUNCT, start, 1);
    }

    std::string_view text_;
    std::string_view file_;
    hb::common::diagnostic_engine &diagnostics_;
    hb::common::comment_table *comments_;
    std::vector<token> tokens_;
    std::size_t pos_ = 0;
    std::size_t line_start_ = 0;
    int line_ = 1;
    int logical_line_ = 1;
    bool space_before_ = false;
    bool is_full_case_ = false;
    bool is_sv_ = false;
};

} // namespace

std::vector<token> tokenize(std::string_view text, std::string_view file,
                            hb::common::diagnostic_engine &diagnostics,
                            hb::common::comment_table *comments)
{
    return scanner(text, file, diagnostics, comments).run();
}

} // namespace hb::verilog
