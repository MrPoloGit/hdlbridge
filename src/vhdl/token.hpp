// token.hpp - VHDL lexical tokens.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>

namespace hb::vhdl
{

enum class token_kind {
    END_OF_FILE,
    ERROR,

    IDENTIFIER,
    DECIMAL_LITERAL,    // 123, 1_000, 1.5, 1.5e3
    BASED_LITERAL,      // 16#FF#, 2#1010#
    BIT_STRING_LITERAL, // X"FF", B"1010", O"17", SX"1F", UB"0101", D"12"
    CHARACTER_LITERAL,  // 'a'
    STRING_LITERAL,     // "text", with "" as an escaped embedded quote

    // Delimiters
    AMPERSAND,           // &
    APOSTROPHE,          // '
    LEFT_PAREN,          // (
    RIGHT_PAREN,         // )
    STAR,                // *
    DOUBLE_STAR,         // **
    PLUS,                // +
    COMMA,               // ,
    MINUS,               // -
    DOT,                 // .
    SLASH,               // /
    COLON,               // :
    SEMICOLON,           // ;
    LESS,                // <
    LESS_EQ,             // <=
    EQUAL,               // =
    GREATER,             // >
    GREATER_EQ,          // >=
    ARROW,               // =>
    COLON_EQ,            // :=
    NOT_EQUAL,           // /=
    BOX,                 // <>
    BAR,                 // |
    LEFT_BRACKET,        // [
    RIGHT_BRACKET,       // ]
    DOUBLE_LT,           // << (external names)
    DOUBLE_GT,           // >> (external names)
    QUESTION,            // ? (2008 matching condition operator)
    QUESTION_EQ,         // ?=
    QUESTION_NOT_EQ,     // ?/=
    QUESTION_LESS,       // ?<
    QUESTION_LESS_EQ,    // ?<=
    QUESTION_GREATER,    // ?>
    QUESTION_GREATER_EQ, // ?>=

    // Keywords: VHDL-93 plus the VHDL-2008 additions this RTL subset needs (docs/PLAN.md section
    // 1). PSL/verification-only 2008 keywords (property, sequence, cover, ...) are left out: out of
    // scope, and never recognized anyway.
    KW_ABS,
    KW_ACCESS,
    KW_AFTER,
    KW_ALIAS,
    KW_ALL,
    KW_AND,
    KW_ARCHITECTURE,
    KW_ARRAY,
    KW_ASSERT,
    KW_ATTRIBUTE,
    KW_BEGIN,
    KW_BLOCK,
    KW_BODY,
    KW_BUFFER,
    KW_BUS,
    KW_CASE,
    KW_COMPONENT,
    KW_CONFIGURATION,
    KW_CONSTANT,
    KW_CONTEXT,
    KW_DISCONNECT,
    KW_DOWNTO,
    KW_ELSE,
    KW_ELSIF,
    KW_END,
    KW_ENTITY,
    KW_EXIT,
    KW_FILE,
    KW_FOR,
    KW_FORCE,
    KW_FUNCTION,
    KW_GENERATE,
    KW_GENERIC,
    KW_GROUP,
    KW_GUARDED,
    KW_IF,
    KW_IMPURE,
    KW_IN,
    KW_INERTIAL,
    KW_INOUT,
    KW_IS,
    KW_LABEL,
    KW_LIBRARY,
    KW_LINKAGE,
    KW_LITERAL,
    KW_LOOP,
    KW_MAP,
    KW_MOD,
    KW_NAND,
    KW_NEW,
    KW_NEXT,
    KW_NOR,
    KW_NOT,
    KW_NULL,
    KW_OF,
    KW_ON,
    KW_OPEN,
    KW_OR,
    KW_OTHERS,
    KW_OUT,
    KW_PACKAGE,
    KW_PORT,
    KW_POSTPONED,
    KW_PROCEDURE,
    KW_PROCESS,
    KW_PROTECTED,
    KW_PURE,
    KW_RANGE,
    KW_RECORD,
    KW_REGISTER,
    KW_REJECT,
    KW_RELEASE,
    KW_REM,
    KW_REPORT,
    KW_RETURN,
    KW_ROL,
    KW_ROR,
    KW_SELECT,
    KW_SEVERITY,
    KW_SHARED,
    KW_SIGNAL,
    KW_SLA,
    KW_SLL,
    KW_SRA,
    KW_SRL,
    KW_SUBTYPE,
    KW_THEN,
    KW_TO,
    KW_TRANSPORT,
    KW_TYPE,
    KW_UNAFFECTED,
    KW_UNITS,
    KW_UNTIL,
    KW_USE,
    KW_VARIABLE,
    KW_WAIT,
    KW_WHEN,
    KW_WHILE,
    KW_WITH,
    KW_XNOR,
    KW_XOR,
};

struct token {
    token_kind kind = token_kind::END_OF_FILE;
    std::string_view spelling; // raw source text; empty for end_of_file
    int line = 1;
    int column = 1;
};

// A human-readable name for a token kind, e.g. "';'" or "an identifier",
// for use in diagnostic messages.
std::string_view token_kind_name(token_kind kind);

} // namespace hb::vhdl
