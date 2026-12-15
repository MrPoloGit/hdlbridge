// lexer.cpp - VHDL lexical analysis.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/lexer.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <utility>

#include "common/case.hpp"

namespace hb::vhdl
{

namespace
{

bool is_ascii_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

bool is_extended_digit(char c)
{
    return is_ascii_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool is_identifier_char(char c) { return is_ascii_letter(c) || is_ascii_digit(c) || c == '_'; }

using hb::common::to_lower;

const std::unordered_map<std::string_view, token_kind> &keyword_table()
{
    static const std::unordered_map<std::string_view, token_kind> table = {
        {"abs", token_kind::KW_ABS},
        {"access", token_kind::KW_ACCESS},
        {"after", token_kind::KW_AFTER},
        {"alias", token_kind::KW_ALIAS},
        {"all", token_kind::KW_ALL},
        {"and", token_kind::KW_AND},
        {"architecture", token_kind::KW_ARCHITECTURE},
        {"array", token_kind::KW_ARRAY},
        {"assert", token_kind::KW_ASSERT},
        {"attribute", token_kind::KW_ATTRIBUTE},
        {"begin", token_kind::KW_BEGIN},
        {"block", token_kind::KW_BLOCK},
        {"body", token_kind::KW_BODY},
        {"buffer", token_kind::KW_BUFFER},
        {"bus", token_kind::KW_BUS},
        {"case", token_kind::KW_CASE},
        {"component", token_kind::KW_COMPONENT},
        {"configuration", token_kind::KW_CONFIGURATION},
        {"constant", token_kind::KW_CONSTANT},
        {"context", token_kind::KW_CONTEXT},
        {"disconnect", token_kind::KW_DISCONNECT},
        {"downto", token_kind::KW_DOWNTO},
        {"else", token_kind::KW_ELSE},
        {"elsif", token_kind::KW_ELSIF},
        {"end", token_kind::KW_END},
        {"entity", token_kind::KW_ENTITY},
        {"exit", token_kind::KW_EXIT},
        {"file", token_kind::KW_FILE},
        {"for", token_kind::KW_FOR},
        {"force", token_kind::KW_FORCE},
        {"function", token_kind::KW_FUNCTION},
        {"generate", token_kind::KW_GENERATE},
        {"generic", token_kind::KW_GENERIC},
        {"group", token_kind::KW_GROUP},
        {"guarded", token_kind::KW_GUARDED},
        {"if", token_kind::KW_IF},
        {"impure", token_kind::KW_IMPURE},
        {"in", token_kind::KW_IN},
        {"inertial", token_kind::KW_INERTIAL},
        {"inout", token_kind::KW_INOUT},
        {"is", token_kind::KW_IS},
        {"label", token_kind::KW_LABEL},
        {"library", token_kind::KW_LIBRARY},
        {"linkage", token_kind::KW_LINKAGE},
        {"literal", token_kind::KW_LITERAL},
        {"loop", token_kind::KW_LOOP},
        {"map", token_kind::KW_MAP},
        {"mod", token_kind::KW_MOD},
        {"nand", token_kind::KW_NAND},
        {"new", token_kind::KW_NEW},
        {"next", token_kind::KW_NEXT},
        {"nor", token_kind::KW_NOR},
        {"not", token_kind::KW_NOT},
        {"null", token_kind::KW_NULL},
        {"of", token_kind::KW_OF},
        {"on", token_kind::KW_ON},
        {"open", token_kind::KW_OPEN},
        {"or", token_kind::KW_OR},
        {"others", token_kind::KW_OTHERS},
        {"out", token_kind::KW_OUT},
        {"package", token_kind::KW_PACKAGE},
        {"port", token_kind::KW_PORT},
        {"postponed", token_kind::KW_POSTPONED},
        {"procedure", token_kind::KW_PROCEDURE},
        {"process", token_kind::KW_PROCESS},
        {"protected", token_kind::KW_PROTECTED},
        {"pure", token_kind::KW_PURE},
        {"range", token_kind::KW_RANGE},
        {"record", token_kind::KW_RECORD},
        {"register", token_kind::KW_REGISTER},
        {"reject", token_kind::KW_REJECT},
        {"release", token_kind::KW_RELEASE},
        {"rem", token_kind::KW_REM},
        {"report", token_kind::KW_REPORT},
        {"return", token_kind::KW_RETURN},
        {"rol", token_kind::KW_ROL},
        {"ror", token_kind::KW_ROR},
        {"select", token_kind::KW_SELECT},
        {"severity", token_kind::KW_SEVERITY},
        {"shared", token_kind::KW_SHARED},
        {"signal", token_kind::KW_SIGNAL},
        {"sla", token_kind::KW_SLA},
        {"sll", token_kind::KW_SLL},
        {"sra", token_kind::KW_SRA},
        {"srl", token_kind::KW_SRL},
        {"subtype", token_kind::KW_SUBTYPE},
        {"then", token_kind::KW_THEN},
        {"to", token_kind::KW_TO},
        {"transport", token_kind::KW_TRANSPORT},
        {"type", token_kind::KW_TYPE},
        {"unaffected", token_kind::KW_UNAFFECTED},
        {"units", token_kind::KW_UNITS},
        {"until", token_kind::KW_UNTIL},
        {"use", token_kind::KW_USE},
        {"variable", token_kind::KW_VARIABLE},
        {"wait", token_kind::KW_WAIT},
        {"when", token_kind::KW_WHEN},
        {"while", token_kind::KW_WHILE},
        {"with", token_kind::KW_WITH},
        {"xnor", token_kind::KW_XNOR},
        {"xor", token_kind::KW_XOR},
    };
    return table;
}

bool is_bit_string_prefix(std::string_view lower)
{
    return lower == "b" || lower == "o" || lower == "x" || lower == "ub" || lower == "uo" ||
           lower == "ux" || lower == "sb" || lower == "so" || lower == "sx" || lower == "d";
}

} // namespace

lexer::lexer(std::string_view text, std::string file_name,
             hb::common::diagnostic_engine &diagnostics, hb::common::comment_table *comments)
    : text_(text), file_name_(std::move(file_name)), diagnostics_(diagnostics), comments_(comments)
{
}

char lexer::peek(std::size_t ahead) const
{
    std::size_t idx = pos_ + ahead;
    return idx < text_.size() ? text_[idx] : '\0';
}

char lexer::advance()
{
    char c = text_[pos_];
    ++pos_;
    if (c == '\n') {
        ++line_;
        column_ = 1;
    } else {
        ++column_;
    }
    return c;
}

void lexer::skip_trivia()
{
    while (true) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
            continue;
        }
        if (c == '-' && peek(1) == '-') {
            int start_line = line_;
            int start_column = column_;
            std::size_t text_start = pos_ + 2;
            synthesis_pragma pragma = skip_line_comment();
            if (pragma == synthesis_pragma::OFF) {
                skip_untranslated_region(start_line, start_column);
            } else if (pragma == synthesis_pragma::NONE) {
                record_comment(start_line, text_.substr(text_start, pos_ - text_start));
            }
            continue;
        }
        if (c == '/' && peek(1) == '*') {
            int start_line = line_;
            int start_column = column_;
            advance();
            advance();
            std::size_t text_start = pos_;
            skip_block_comment(start_line, start_column);
            std::string_view body = text_.substr(text_start, pos_ - text_start);
            if (body.ends_with("*/")) {
                body.remove_suffix(2);
            }
            // One entry per line, since the output only has line comments.
            for (int line = start_line; !body.empty(); ++line) {
                std::size_t end = std::min(body.find('\n'), body.size());
                record_comment(line, body.substr(0, end));
                body.remove_prefix(std::min(end + 1, body.size()));
            }
            continue;
        }
        break;
    }
}

void lexer::record_comment(int line, std::string_view text)
{
    if (!comments_) {
        return;
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    auto &lines = comments_->code.contains(line) ? comments_->trailing : comments_->own;
    lines[line] = text;
}

// Skips to the end of the line, reporting whether the comment was a synthesis pragma.
lexer::synthesis_pragma lexer::skip_line_comment()
{
    std::size_t start = pos_ + 2;
    while (pos_ < text_.size() && peek() != '\n') {
        advance();
    }
    std::string words;
    for (char c : text_.substr(std::min(start, pos_), pos_ - std::min(start, pos_))) {
        if (c != ' ' && c != '\t' && c != '\r') {
            words += hb::common::to_lower(c);
        } else if (!words.empty() && words.back() != ' ') {
            words += ' ';
        }
    }
    for (std::string_view tool : {"pragma ", "synthesis ", "synopsys "}) {
        if (words.starts_with(std::string(tool) + "translate_off") ||
            words.starts_with(std::string(tool) + "synthesis_off")) {
            return synthesis_pragma::OFF;
        }
        if (words.starts_with(std::string(tool) + "translate_on") ||
            words.starts_with(std::string(tool) + "synthesis_on")) {
            return synthesis_pragma::ON;
        }
    }
    if (words.starts_with("rtl_synthesis off")) {
        return synthesis_pragma::OFF;
    }
    return words.starts_with("rtl_synthesis on") ? synthesis_pragma::ON : synthesis_pragma::NONE;
}

// Synthesis tools never see what 'translate_off' encloses, so converting it would add behaviour.
void lexer::skip_untranslated_region(int start_line, int start_column)
{
    diagnostics_.report(hb::common::severity::NOTE, {file_name_, start_line, start_column},
                        "skipping the simulation-only region that starts here", "TRANSLATEOFF");
    while (pos_ < text_.size()) {
        if (peek() == '-' && peek(1) == '-') {
            if (skip_line_comment() == synthesis_pragma::ON) {
                return;
            }
        } else {
            advance();
        }
    }
    diagnostics_.report(hb::common::severity::ERROR, {file_name_, start_line, start_column},
                        "this 'translate_off' region has no matching 'translate_on'");
}

void lexer::skip_block_comment(int start_line, int start_column)
{
    while (true) {
        if (pos_ >= text_.size()) {
            diagnostics_.report(hb::common::severity::ERROR, {file_name_, start_line, start_column},
                                "unterminated block comment");
            return;
        }
        if (peek() == '*' && peek(1) == '/') {
            advance();
            advance();
            return;
        }
        advance();
    }
}

void lexer::scan_digit_run(bool extended)
{
    auto is_digit = [extended](char c) {
        return extended ? is_extended_digit(c) : is_ascii_digit(c);
    };
    while (is_digit(peek()) || (peek() == '_' && is_digit(peek(1)))) {
        advance();
    }
}

bool lexer::exponent_follows() const
{
    if (peek() != 'e' && peek() != 'E') {
        return false;
    }
    std::size_t i = 1;
    if (peek(i) == '+' || peek(i) == '-') {
        ++i;
    }
    return is_ascii_digit(peek(i));
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
token lexer::make_token(token_kind kind, std::size_t start, int start_line, int start_column)
{
    token t;
    t.kind = kind;
    t.spelling = text_.substr(start, pos_ - start);
    t.line = start_line;
    t.column = start_column;
    return t;
}

token lexer::error_at(std::size_t start, int start_line, int start_column, std::string message)
{
    diagnostics_.report(hb::common::severity::ERROR, {file_name_, start_line, start_column},
                        std::move(message));
    return make_token(token_kind::ERROR, start, start_line, start_column);
}

token lexer::next()
{
    skip_trivia();
    if (comments_ && pos_ < text_.size()) {
        comments_->code.insert(line_);
    }
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;

    if (pos_ >= text_.size()) {
        return make_token(token_kind::END_OF_FILE, start, start_line, start_column);
    }

    char c = peek();
    if (is_ascii_letter(c)) {
        return lex_identifier_or_keyword();
    }
    if (is_ascii_digit(c)) {
        return lex_number();
    }
    if (c == '\\') {
        return lex_extended_identifier();
    }
    if (c == '"') {
        return lex_string_literal();
    }
    if (c == '\'') {
        if (peek(1) != '\0' && peek(2) == '\'') {
            advance();
            advance();
            advance();
            return make_token(token_kind::CHARACTER_LITERAL, start, start_line, start_column);
        }
        advance();
        return make_token(token_kind::APOSTROPHE, start, start_line, start_column);
    }
    return lex_delimiter();
}

token lexer::lex_identifier_or_keyword()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;
    while (is_identifier_char(peek())) {
        advance();
    }
    std::string_view spelling = text_.substr(start, pos_ - start);

    if (peek() == '"' && is_bit_string_prefix(to_lower(spelling))) {
        return lex_bit_string_literal(spelling, start, start_line, start_column);
    }

    auto it = keyword_table().find(to_lower(spelling));
    token_kind kind = it != keyword_table().end() ? it->second : token_kind::IDENTIFIER;
    return make_token(kind, start, start_line, start_column);
}

token lexer::lex_extended_identifier()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;
    advance(); // opening backslash

    while (true) {
        if (pos_ >= text_.size() || peek() == '\n') {
            return error_at(start, start_line, start_column, "unterminated extended identifier");
        }
        if (peek() == '\\') {
            advance();
            if (peek() == '\\') {
                advance(); // doubled backslash: a literal backslash in the name
                continue;
            }
            break; // the single backslash just consumed closes the identifier
        }
        advance();
    }
    if (pos_ - start < 3) {
        return error_at(start, start_line, start_column, "empty extended identifier");
    }
    return make_token(token_kind::IDENTIFIER, start, start_line, start_column);
}

token lexer::lex_number()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;

    scan_digit_run(false); // integer part, or the base of a based literal

    if (peek() == '#') {
        advance();
        scan_digit_run(true);
        if (peek() == '.' && is_extended_digit(peek(1))) {
            advance();
            scan_digit_run(true);
        }
        if (peek() != '#') {
            return error_at(start, start_line, start_column, "unterminated based literal");
        }
        advance();
        if (exponent_follows()) {
            advance();
            if (peek() == '+' || peek() == '-') {
                advance();
            }
            scan_digit_run(false);
        }
        return make_token(token_kind::BASED_LITERAL, start, start_line, start_column);
    }

    if (peek() == '.' && is_ascii_digit(peek(1))) {
        advance();
        scan_digit_run(false);
    }
    if (exponent_follows()) {
        advance();
        if (peek() == '+' || peek() == '-') {
            advance();
        }
        scan_digit_run(false);
    }
    return make_token(token_kind::DECIMAL_LITERAL, start, start_line, start_column);
}

token lexer::lex_string_literal()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;
    advance(); // opening quote

    while (true) {
        if (pos_ >= text_.size() || peek() == '\n') {
            return error_at(start, start_line, start_column, "unterminated string literal");
        }
        if (peek() == '"') {
            advance();
            if (peek() == '"') {
                advance(); // escaped quote
                continue;
            }
            break;
        }
        advance();
    }
    return make_token(token_kind::STRING_LITERAL, start, start_line, start_column);
}

token lexer::lex_bit_string_literal(std::string_view prefix, std::size_t start, int start_line,
                                    int start_column)
{
    (void)prefix; // the base isn't validated against content until M3
    advance();    // opening quote
    while (pos_ < text_.size() && peek() != '"' && peek() != '\n') {
        advance();
    }
    if (pos_ >= text_.size() || peek() == '\n') {
        return error_at(start, start_line, start_column, "unterminated bit string literal");
    }
    advance(); // closing quote
    return make_token(token_kind::BIT_STRING_LITERAL, start, start_line, start_column);
}

token lexer::lex_delimiter()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;
    char c = advance();

    switch (c) {
    case '&':
        return make_token(token_kind::AMPERSAND, start, start_line, start_column);
    case '(':
        return make_token(token_kind::LEFT_PAREN, start, start_line, start_column);
    case ')':
        return make_token(token_kind::RIGHT_PAREN, start, start_line, start_column);
    case '*':
        if (peek() == '*') {
            advance();
            return make_token(token_kind::DOUBLE_STAR, start, start_line, start_column);
        }
        return make_token(token_kind::STAR, start, start_line, start_column);
    case '+':
        return make_token(token_kind::PLUS, start, start_line, start_column);
    case ',':
        return make_token(token_kind::COMMA, start, start_line, start_column);
    case '-':
        return make_token(token_kind::MINUS, start, start_line, start_column);
    case '.':
        return make_token(token_kind::DOT, start, start_line, start_column);
    case '/':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::NOT_EQUAL, start, start_line, start_column);
        }
        return make_token(token_kind::SLASH, start, start_line, start_column);
    case ':':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::COLON_EQ, start, start_line, start_column);
        }
        return make_token(token_kind::COLON, start, start_line, start_column);
    case ';':
        return make_token(token_kind::SEMICOLON, start, start_line, start_column);
    case '<':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::LESS_EQ, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            return make_token(token_kind::BOX, start, start_line, start_column);
        }
        if (peek() == '<') {
            advance();
            return make_token(token_kind::DOUBLE_LT, start, start_line, start_column);
        }
        return make_token(token_kind::LESS, start, start_line, start_column);
    case '=':
        if (peek() == '>') {
            advance();
            return make_token(token_kind::ARROW, start, start_line, start_column);
        }
        return make_token(token_kind::EQUAL, start, start_line, start_column);
    case '>':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::GREATER_EQ, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            return make_token(token_kind::DOUBLE_GT, start, start_line, start_column);
        }
        return make_token(token_kind::GREATER, start, start_line, start_column);
    case '|':
        return make_token(token_kind::BAR, start, start_line, start_column);
    case '[':
        return make_token(token_kind::LEFT_BRACKET, start, start_line, start_column);
    case ']':
        return make_token(token_kind::RIGHT_BRACKET, start, start_line, start_column);
    case '?':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::QUESTION_EQ, start, start_line, start_column);
        }
        if (peek() == '/' && peek(1) == '=') {
            advance();
            advance();
            return make_token(token_kind::QUESTION_NOT_EQ, start, start_line, start_column);
        }
        if (peek() == '<') {
            advance();
            if (peek() == '=') {
                advance();
                return make_token(token_kind::QUESTION_LESS_EQ, start, start_line, start_column);
            }
            return make_token(token_kind::QUESTION_LESS, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            if (peek() == '=') {
                advance();
                return make_token(token_kind::QUESTION_GREATER_EQ, start, start_line, start_column);
            }
            return make_token(token_kind::QUESTION_GREATER, start, start_line, start_column);
        }
        return make_token(token_kind::QUESTION, start, start_line, start_column);
    default:
        return error_at(start, start_line, start_column,
                        std::format("unexpected character '{}'", c));
    }
}

} // namespace hb::vhdl
