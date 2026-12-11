// test_lexer.cpp - behavior: VHDL tokenization.
// SPDX-License-Identifier: Apache-2.0
#include "common/diagnostics.hpp"
#include "testing.hpp"
#include "vhdl/lexer.hpp"

using hb::common::diagnostic_engine;
using hb::vhdl::lexer;
using hb::vhdl::token_kind;

namespace
{

std::vector<hb::vhdl::token> lex_all(std::string_view text, diagnostic_engine &diagnostics)
{
    lexer lex(text, "test.vhd", diagnostics);
    std::vector<hb::vhdl::token> tokens;
    while (true) {
        hb::vhdl::token t = lex.next();
        tokens.push_back(t);
        if (t.kind == token_kind::end_of_file) {
            break;
        }
    }
    return tokens;
}

} // namespace

HB_TEST(lexer_recognizes_keywords_case_insensitively)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("Entity ENTITY entity", diagnostics);
    HB_EXPECT(tokens.size() == 4); // 3 keywords + eof
    HB_EXPECT(tokens[0].kind == token_kind::kw_entity);
    HB_EXPECT(tokens[1].kind == token_kind::kw_entity);
    HB_EXPECT(tokens[2].kind == token_kind::kw_entity);
    HB_EXPECT(tokens[0].spelling == "Entity"); // original spelling is kept
}

HB_TEST(lexer_recognizes_identifiers)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("my_signal_1", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::identifier);
    HB_EXPECT(tokens[0].spelling == "my_signal_1");
}

HB_TEST(lexer_recognizes_extended_identifiers)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all(R"(\my signal\)", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::identifier);
    HB_EXPECT(tokens[0].spelling == R"(\my signal\)");
    HB_EXPECT(!diagnostics.has_errors());
}

HB_TEST(lexer_skips_line_and_block_comments)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("signal -- a comment\n/* block */ a", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::kw_signal);
    HB_EXPECT(tokens[1].kind == token_kind::identifier);
    HB_EXPECT(tokens[1].spelling == "a");
    HB_EXPECT(!diagnostics.has_errors());
}

HB_TEST(lexer_reports_unterminated_block_comment)
{
    diagnostic_engine diagnostics;
    lex_all("a /* never closed", diagnostics);
    HB_EXPECT(diagnostics.has_errors());
}

HB_TEST(lexer_distinguishes_apostrophe_and_character_literal)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("sig'event '1'", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::identifier);
    HB_EXPECT(tokens[1].kind == token_kind::apostrophe);
    HB_EXPECT(tokens[2].kind == token_kind::identifier); // "event"
    HB_EXPECT(tokens[3].kind == token_kind::character_literal);
    HB_EXPECT(tokens[3].spelling == "'1'");
}

HB_TEST(lexer_recognizes_bit_string_literals)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all(R"(X"FF" B"1010" UX"1F")", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::bit_string_literal);
    HB_EXPECT(tokens[0].spelling == R"(X"FF")");
    HB_EXPECT(tokens[1].kind == token_kind::bit_string_literal);
    HB_EXPECT(tokens[2].kind == token_kind::bit_string_literal);
    HB_EXPECT(tokens[2].spelling == R"(UX"1F")");
}

HB_TEST(lexer_recognizes_decimal_and_based_literals)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("123 1_000 1.5 1.5e3 16#FF# 2#1010#", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::decimal_literal);
    HB_EXPECT(tokens[0].spelling == "123");
    HB_EXPECT(tokens[1].spelling == "1_000");
    HB_EXPECT(tokens[2].spelling == "1.5");
    HB_EXPECT(tokens[3].spelling == "1.5e3");
    HB_EXPECT(tokens[4].kind == token_kind::based_literal);
    HB_EXPECT(tokens[4].spelling == "16#FF#");
    HB_EXPECT(tokens[5].spelling == "2#1010#");
}

HB_TEST(lexer_recognizes_string_literals_with_escaped_quote)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all(R"("say ""hi""")", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::string_literal);
    HB_EXPECT(tokens[0].spelling == R"("say ""hi""")");
}

HB_TEST(lexer_recognizes_compound_delimiters)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all(":= => /= <= >= <> ** << >>", diagnostics);
    HB_EXPECT(tokens[0].kind == token_kind::colon_eq);
    HB_EXPECT(tokens[1].kind == token_kind::arrow);
    HB_EXPECT(tokens[2].kind == token_kind::not_equal);
    HB_EXPECT(tokens[3].kind == token_kind::less_eq);
    HB_EXPECT(tokens[4].kind == token_kind::greater_eq);
    HB_EXPECT(tokens[5].kind == token_kind::box);
    HB_EXPECT(tokens[6].kind == token_kind::double_star);
    HB_EXPECT(tokens[7].kind == token_kind::double_lt);
    HB_EXPECT(tokens[8].kind == token_kind::double_gt);
}

HB_TEST(lexer_tracks_line_and_column)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("a\nbb c", diagnostics);
    HB_EXPECT(tokens[0].line == 1 && tokens[0].column == 1);
    HB_EXPECT(tokens[1].line == 2 && tokens[1].column == 1);
    HB_EXPECT(tokens[2].line == 2 && tokens[2].column == 4);
}

HB_TEST(lexer_reports_unexpected_character)
{
    diagnostic_engine diagnostics;
    auto tokens = lex_all("a $ b", diagnostics);
    HB_EXPECT(diagnostics.has_errors());
    HB_EXPECT(tokens[1].kind == token_kind::error);
}
