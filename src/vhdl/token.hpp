// token.hpp - VHDL lexical tokens.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string_view>

namespace hb::vhdl
{

enum class token_kind {
    end_of_file,
    error,

    identifier,
    decimal_literal,    // 123, 1_000, 1.5, 1.5e3
    based_literal,      // 16#FF#, 2#1010#
    bit_string_literal, // X"FF", B"1010", O"17", SX"1F", UB"0101", D"12"
    character_literal,  // 'a'
    string_literal,     // "text", with "" as an escaped embedded quote

    // Delimiters
    ampersand,           // &
    apostrophe,          // '
    left_paren,          // (
    right_paren,         // )
    star,                // *
    double_star,         // **
    plus,                // +
    comma,               // ,
    minus,               // -
    dot,                 // .
    slash,               // /
    colon,               // :
    semicolon,           // ;
    less,                // <
    less_eq,             // <=
    equal,               // =
    greater,             // >
    greater_eq,          // >=
    arrow,               // =>
    colon_eq,            // :=
    not_equal,           // /=
    box,                 // <>
    bar,                 // |
    left_bracket,        // [
    right_bracket,       // ]
    double_lt,           // << (external names)
    double_gt,           // >> (external names)
    question,            // ? (2008 matching condition operator)
    question_eq,         // ?=
    question_not_eq,     // ?/=
    question_less,       // ?<
    question_less_eq,    // ?<=
    question_greater,    // ?>
    question_greater_eq, // ?>=

    // Keywords: VHDL-93 plus the VHDL-2008 additions this project's RTL
    // subset needs (see docs/PLAN.md section 1). PSL/verification-only
    // 2008 keywords (property, sequence, cover, ...) are left out; they
    // are out of scope and would otherwise never be recognized anyway.
    kw_abs,
    kw_access,
    kw_after,
    kw_alias,
    kw_all,
    kw_and,
    kw_architecture,
    kw_array,
    kw_assert,
    kw_attribute,
    kw_begin,
    kw_block,
    kw_body,
    kw_buffer,
    kw_bus,
    kw_case,
    kw_component,
    kw_configuration,
    kw_constant,
    kw_context,
    kw_disconnect,
    kw_downto,
    kw_else,
    kw_elsif,
    kw_end,
    kw_entity,
    kw_exit,
    kw_file,
    kw_for,
    kw_force,
    kw_function,
    kw_generate,
    kw_generic,
    kw_group,
    kw_guarded,
    kw_if,
    kw_impure,
    kw_in,
    kw_inertial,
    kw_inout,
    kw_is,
    kw_label,
    kw_library,
    kw_linkage,
    kw_literal,
    kw_loop,
    kw_map,
    kw_mod,
    kw_nand,
    kw_new,
    kw_next,
    kw_nor,
    kw_not,
    kw_null,
    kw_of,
    kw_on,
    kw_open,
    kw_or,
    kw_others,
    kw_out,
    kw_package,
    kw_port,
    kw_postponed,
    kw_procedure,
    kw_process,
    kw_protected,
    kw_pure,
    kw_range,
    kw_record,
    kw_register,
    kw_reject,
    kw_release,
    kw_rem,
    kw_report,
    kw_return,
    kw_rol,
    kw_ror,
    kw_select,
    kw_severity,
    kw_shared,
    kw_signal,
    kw_sla,
    kw_sll,
    kw_sra,
    kw_srl,
    kw_subtype,
    kw_then,
    kw_to,
    kw_transport,
    kw_type,
    kw_unaffected,
    kw_units,
    kw_until,
    kw_use,
    kw_variable,
    kw_wait,
    kw_when,
    kw_while,
    kw_with,
    kw_xnor,
    kw_xor,
};

struct token {
    token_kind kind = token_kind::end_of_file;
    std::string_view spelling; // raw source text; empty for end_of_file
    int line = 1;
    int column = 1;
};

// A human-readable name for a token kind, e.g. "';'" or "an identifier",
// for use in diagnostic messages.
std::string_view token_kind_name(token_kind kind);

} // namespace hb::vhdl
