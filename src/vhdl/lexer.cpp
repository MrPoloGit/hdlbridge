// lexer.cpp - VHDL lexical analysis.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/lexer.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <unordered_map>
#include <utility>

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

char ascii_to_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string to_lower_copy(std::string_view text)
{
    std::string result(text);
    for (char &c : result) {
        c = ascii_to_lower(c);
    }
    return result;
}

const std::unordered_map<std::string_view, token_kind> &keyword_table()
{
    static const std::unordered_map<std::string_view, token_kind> table = {
        {"abs", token_kind::kw_abs},
        {"access", token_kind::kw_access},
        {"after", token_kind::kw_after},
        {"alias", token_kind::kw_alias},
        {"all", token_kind::kw_all},
        {"and", token_kind::kw_and},
        {"architecture", token_kind::kw_architecture},
        {"array", token_kind::kw_array},
        {"assert", token_kind::kw_assert},
        {"attribute", token_kind::kw_attribute},
        {"begin", token_kind::kw_begin},
        {"block", token_kind::kw_block},
        {"body", token_kind::kw_body},
        {"buffer", token_kind::kw_buffer},
        {"bus", token_kind::kw_bus},
        {"case", token_kind::kw_case},
        {"component", token_kind::kw_component},
        {"configuration", token_kind::kw_configuration},
        {"constant", token_kind::kw_constant},
        {"context", token_kind::kw_context},
        {"disconnect", token_kind::kw_disconnect},
        {"downto", token_kind::kw_downto},
        {"else", token_kind::kw_else},
        {"elsif", token_kind::kw_elsif},
        {"end", token_kind::kw_end},
        {"entity", token_kind::kw_entity},
        {"exit", token_kind::kw_exit},
        {"file", token_kind::kw_file},
        {"for", token_kind::kw_for},
        {"force", token_kind::kw_force},
        {"function", token_kind::kw_function},
        {"generate", token_kind::kw_generate},
        {"generic", token_kind::kw_generic},
        {"group", token_kind::kw_group},
        {"guarded", token_kind::kw_guarded},
        {"if", token_kind::kw_if},
        {"impure", token_kind::kw_impure},
        {"in", token_kind::kw_in},
        {"inertial", token_kind::kw_inertial},
        {"inout", token_kind::kw_inout},
        {"is", token_kind::kw_is},
        {"label", token_kind::kw_label},
        {"library", token_kind::kw_library},
        {"linkage", token_kind::kw_linkage},
        {"literal", token_kind::kw_literal},
        {"loop", token_kind::kw_loop},
        {"map", token_kind::kw_map},
        {"mod", token_kind::kw_mod},
        {"nand", token_kind::kw_nand},
        {"new", token_kind::kw_new},
        {"next", token_kind::kw_next},
        {"nor", token_kind::kw_nor},
        {"not", token_kind::kw_not},
        {"null", token_kind::kw_null},
        {"of", token_kind::kw_of},
        {"on", token_kind::kw_on},
        {"open", token_kind::kw_open},
        {"or", token_kind::kw_or},
        {"others", token_kind::kw_others},
        {"out", token_kind::kw_out},
        {"package", token_kind::kw_package},
        {"port", token_kind::kw_port},
        {"postponed", token_kind::kw_postponed},
        {"procedure", token_kind::kw_procedure},
        {"process", token_kind::kw_process},
        {"protected", token_kind::kw_protected},
        {"pure", token_kind::kw_pure},
        {"range", token_kind::kw_range},
        {"record", token_kind::kw_record},
        {"register", token_kind::kw_register},
        {"reject", token_kind::kw_reject},
        {"release", token_kind::kw_release},
        {"rem", token_kind::kw_rem},
        {"report", token_kind::kw_report},
        {"return", token_kind::kw_return},
        {"rol", token_kind::kw_rol},
        {"ror", token_kind::kw_ror},
        {"select", token_kind::kw_select},
        {"severity", token_kind::kw_severity},
        {"shared", token_kind::kw_shared},
        {"signal", token_kind::kw_signal},
        {"sla", token_kind::kw_sla},
        {"sll", token_kind::kw_sll},
        {"sra", token_kind::kw_sra},
        {"srl", token_kind::kw_srl},
        {"subtype", token_kind::kw_subtype},
        {"then", token_kind::kw_then},
        {"to", token_kind::kw_to},
        {"transport", token_kind::kw_transport},
        {"type", token_kind::kw_type},
        {"unaffected", token_kind::kw_unaffected},
        {"units", token_kind::kw_units},
        {"until", token_kind::kw_until},
        {"use", token_kind::kw_use},
        {"variable", token_kind::kw_variable},
        {"wait", token_kind::kw_wait},
        {"when", token_kind::kw_when},
        {"while", token_kind::kw_while},
        {"with", token_kind::kw_with},
        {"xnor", token_kind::kw_xnor},
        {"xor", token_kind::kw_xor},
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
            if (pragma == synthesis_pragma::off) {
                skip_untranslated_region(start_line, start_column);
            } else if (pragma == synthesis_pragma::none) {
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
            words += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!words.empty() && words.back() != ' ') {
            words += ' ';
        }
    }
    for (std::string_view tool : {"pragma ", "synthesis ", "synopsys "}) {
        if (words.starts_with(std::string(tool) + "translate_off") ||
            words.starts_with(std::string(tool) + "synthesis_off")) {
            return synthesis_pragma::off;
        }
        if (words.starts_with(std::string(tool) + "translate_on") ||
            words.starts_with(std::string(tool) + "synthesis_on")) {
            return synthesis_pragma::on;
        }
    }
    if (words.starts_with("rtl_synthesis off")) {
        return synthesis_pragma::off;
    }
    return words.starts_with("rtl_synthesis on") ? synthesis_pragma::on : synthesis_pragma::none;
}

// Synthesis tools never see what 'translate_off' encloses, so converting it would add behaviour.
void lexer::skip_untranslated_region(int start_line, int start_column)
{
    diagnostics_.report(hb::common::severity::note, {file_name_, start_line, start_column},
                        "skipping the simulation-only region that starts here", "TRANSLATEOFF");
    while (pos_ < text_.size()) {
        if (peek() == '-' && peek(1) == '-') {
            if (skip_line_comment() == synthesis_pragma::on) {
                return;
            }
        } else {
            advance();
        }
    }
    diagnostics_.report(hb::common::severity::error, {file_name_, start_line, start_column},
                        "this 'translate_off' region has no matching 'translate_on'");
}

void lexer::skip_block_comment(int start_line, int start_column)
{
    while (true) {
        if (pos_ >= text_.size()) {
            diagnostics_.report(hb::common::severity::error, {file_name_, start_line, start_column},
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
    diagnostics_.report(hb::common::severity::error, {file_name_, start_line, start_column},
                        std::move(message));
    return make_token(token_kind::error, start, start_line, start_column);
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
        return make_token(token_kind::end_of_file, start, start_line, start_column);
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
            return make_token(token_kind::character_literal, start, start_line, start_column);
        }
        advance();
        return make_token(token_kind::apostrophe, start, start_line, start_column);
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

    if (peek() == '"' && is_bit_string_prefix(to_lower_copy(spelling))) {
        return lex_bit_string_literal(spelling, start, start_line, start_column);
    }

    auto it = keyword_table().find(to_lower_copy(spelling));
    token_kind kind = it != keyword_table().end() ? it->second : token_kind::identifier;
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
    return make_token(token_kind::identifier, start, start_line, start_column);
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
        return make_token(token_kind::based_literal, start, start_line, start_column);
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
    return make_token(token_kind::decimal_literal, start, start_line, start_column);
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
    return make_token(token_kind::string_literal, start, start_line, start_column);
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
    return make_token(token_kind::bit_string_literal, start, start_line, start_column);
}

token lexer::lex_delimiter()
{
    std::size_t start = pos_;
    int start_line = line_;
    int start_column = column_;
    char c = advance();

    switch (c) {
    case '&':
        return make_token(token_kind::ampersand, start, start_line, start_column);
    case '(':
        return make_token(token_kind::left_paren, start, start_line, start_column);
    case ')':
        return make_token(token_kind::right_paren, start, start_line, start_column);
    case '*':
        if (peek() == '*') {
            advance();
            return make_token(token_kind::double_star, start, start_line, start_column);
        }
        return make_token(token_kind::star, start, start_line, start_column);
    case '+':
        return make_token(token_kind::plus, start, start_line, start_column);
    case ',':
        return make_token(token_kind::comma, start, start_line, start_column);
    case '-':
        return make_token(token_kind::minus, start, start_line, start_column);
    case '.':
        return make_token(token_kind::dot, start, start_line, start_column);
    case '/':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::not_equal, start, start_line, start_column);
        }
        return make_token(token_kind::slash, start, start_line, start_column);
    case ':':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::colon_eq, start, start_line, start_column);
        }
        return make_token(token_kind::colon, start, start_line, start_column);
    case ';':
        return make_token(token_kind::semicolon, start, start_line, start_column);
    case '<':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::less_eq, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            return make_token(token_kind::box, start, start_line, start_column);
        }
        if (peek() == '<') {
            advance();
            return make_token(token_kind::double_lt, start, start_line, start_column);
        }
        return make_token(token_kind::less, start, start_line, start_column);
    case '=':
        if (peek() == '>') {
            advance();
            return make_token(token_kind::arrow, start, start_line, start_column);
        }
        return make_token(token_kind::equal, start, start_line, start_column);
    case '>':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::greater_eq, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            return make_token(token_kind::double_gt, start, start_line, start_column);
        }
        return make_token(token_kind::greater, start, start_line, start_column);
    case '|':
        return make_token(token_kind::bar, start, start_line, start_column);
    case '[':
        return make_token(token_kind::left_bracket, start, start_line, start_column);
    case ']':
        return make_token(token_kind::right_bracket, start, start_line, start_column);
    case '?':
        if (peek() == '=') {
            advance();
            return make_token(token_kind::question_eq, start, start_line, start_column);
        }
        if (peek() == '/' && peek(1) == '=') {
            advance();
            advance();
            return make_token(token_kind::question_not_eq, start, start_line, start_column);
        }
        if (peek() == '<') {
            advance();
            if (peek() == '=') {
                advance();
                return make_token(token_kind::question_less_eq, start, start_line, start_column);
            }
            return make_token(token_kind::question_less, start, start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            if (peek() == '=') {
                advance();
                return make_token(token_kind::question_greater_eq, start, start_line, start_column);
            }
            return make_token(token_kind::question_greater, start, start_line, start_column);
        }
        return make_token(token_kind::question, start, start_line, start_column);
    default:
        return error_at(start, start_line, start_column,
                        std::format("unexpected character '{}'", c));
    }
}

} // namespace hb::vhdl
