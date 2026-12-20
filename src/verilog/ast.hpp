// ast.hpp - the Verilog and SystemVerilog syntax tree. Nodes live in an arena and point into it.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <span>
#include <string_view>

#include "common/node_list.hpp"

namespace hb::verilog
{

struct location {
    std::string_view file;
    int line = 0;
    int column = 0;
};

enum class expr_kind {
    NUMBER,
    STRING,
    NAME,
    BIT_SELECT,  // a[b]
    PART_SELECT, // a[b:c]
    UP_SELECT,   // a[b+:c]
    DOWN_SELECT, // a[b-:c]
    CONCAT,      // {args}
    REPLICATE,   // {a{args}}
    UNARY,       // text a
    BINARY,      // a text b
    TERNARY,     // a ? b : c
    CALL,        // text(args)
    SYSTEM_CALL, // $text(args)
    // SystemVerilog only.
    FILL,    // '0, '1, 'x or 'z; 'bits' is the one bit
    PATTERN, // '{args}: 'keys' parallel, null for a positional item; text "default" for that key
    CAST,    // a'(b): 'a' is the type's name or the size, 'b' the value
    INSIDE,  // a inside {args}
    RANGE,   // [a:b] in an 'inside' list
    MEMBER,  // a.text: a struct field
    STREAM,  // {<<a{args}} or {>>a{args}}: 'text' is the direction, a null 'a' is 1
};

struct expr {
    expr_kind kind = expr_kind::NAME;
    location loc;
    std::string_view text;    // a name, an operator or a string's text
    std::string_view package; // NAME, CALL: the 'pkg' of 'pkg::name'
    std::span<expr *> keys;   // PATTERN only
    expr *a = nullptr;
    expr *b = nullptr;
    expr *c = nullptr;
    std::span<expr *> args;
    // NUMBER only.
    std::string_view bits; // MSB first: '0', '1', 'x', 'z'
    bool is_sized = false;
    bool is_signed = false;
    bool is_written_unsized = false; // a source literal with no size ('unsized=error')
};

enum class stmt_kind {
    BLOCK,
    ASSIGN,
    IF,
    CASE,
    SYSTEM_TASK,
    TASK_CALL,
    FOR,
    WHILE,  // value is the condition, then_body the body
    REPEAT, // value is the count
    RETURN, // value may be null
    EMPTY,
};

enum class case_kind {
    EXACT,
    Z, // casez
    X, // casex
};

struct stmt;

struct case_item {
    std::span<expr *> values; // empty for 'default'
    stmt *body = nullptr;
    location loc;
};

struct stmt {
    stmt_kind kind = stmt_kind::EMPTY;
    location loc;
    std::string_view name; // a system task's name
    std::span<stmt *> body;
    expr *target = nullptr;
    expr *value = nullptr;  // ASSIGN: the right side; CASE: the selector; IF, FOR: the condition
    std::span<expr *> args; // SYSTEM_TASK, TASK_CALL
    stmt *start = nullptr;  // FOR: its two assignments; the body is then_body
    stmt *step = nullptr;
    bool is_blocking = false;
    stmt *then_body = nullptr;
    stmt *else_body = nullptr;
    case_kind matching = case_kind::EXACT;
    bool is_full_case = false;
    bool is_unique = false; // 'unique case' or 'priority case'
    bool is_inside = false; // 'case (x) inside': items may be ranges and wildcards
    std::span<case_item> items;
};

struct type_ref;

struct range {
    expr *msb = nullptr; // null when there is no range
    expr *lsb = nullptr;
};

struct struct_field {
    std::string_view name;
    location loc;
    type_ref *type = nullptr;
};

struct enum_member {
    std::string_view name;
    location loc;
    expr *value = nullptr; // null: one more than the member before
};

enum class type_kind {
    BITS,   // 'logic', 'bit', 'reg', 'wire' or nothing, with its packed dimensions
    ATOM,   // 'integer', 'int', 'shortint', 'longint' or 'byte'
    NAMED,  // a typedef's name
    STRUCT, // 'struct packed'
    ENUM,
};

// A data type as written. SystemVerilog only; Verilog declarations use 'decl::packed'.
struct type_ref {
    type_kind kind = type_kind::BITS;
    location loc;
    std::string_view package; // NAMED: the 'pkg' of 'pkg::name'
    std::string_view name;    // NAMED
    bool is_signed = false;
    int atom_width = 0;             // ATOM
    std::span<range> dims;          // packed dimensions, the outermost first
    type_ref *base = nullptr;       // ENUM: the type its values have; null for 'int'
    std::span<struct_field> fields; // STRUCT, the first in the most significant bits
    std::span<enum_member> members; // ENUM
};

enum class net_kind {
    NONE, // a port declared without 'wire' or 'reg'
    WIRE,
    REG,
    INTEGER,
};

enum class direction {
    NONE,
    INPUT,
    OUTPUT,
    INOUT,
};

struct decl {
    std::string_view name;
    location loc;
    net_kind kind = net_kind::NONE;
    direction dir = direction::NONE;
    bool is_signed = false;
    range packed;
    range unpacked;                  // a memory
    expr *init = nullptr;            // 'wire a = b' or 'reg q = 0'
    struct type_ref *type = nullptr; // SystemVerilog; then 'packed' and 'is_signed' are unused
};

struct parameter {
    std::string_view name;
    location loc;
    bool is_local = false;
    bool is_signed = false;
    bool is_integer = false;
    range packed;
    range unpacked; // an array of constants
    expr *value = nullptr;
    type_ref *type = nullptr; // SystemVerilog
};

enum class edge_kind {
    LEVEL,
    POSEDGE,
    NEGEDGE,
};

struct event {
    edge_kind edge = edge_kind::LEVEL;
    expr *signal = nullptr;
};

struct connection {
    std::string_view name; // empty when connected by position
    expr *value = nullptr; // null when left open
    location loc;
};

struct instance {
    std::string_view module_name;
    std::string_view name;
    std::span<connection> parameters;
    std::span<connection> ports;
};

// A function or task. A function's result is assigned to its own name.
struct routine {
    std::string_view name;
    location loc;
    bool is_function = false;
    decl *result = nullptr;  // functions only
    std::span<decl *> ports; // in call order
    std::span<decl *> locals;
    stmt *body = nullptr;
};

struct item;

// The items of a generate branch or loop; 'name' is empty without ': name'.
struct generate_block {
    std::string_view name;
    hb::common::node_list<item> items;
};

enum class item_kind {
    DECL,
    PARAMETER,
    ASSIGN,
    ALWAYS,
    INITIAL,
    INSTANCE,
    ROUTINE,
    GENVAR,
    GENERATE_IF,
    GENERATE_FOR,
    GENERATE_BLOCK, // a bare 'begin .. end'
    TYPEDEF,        // 'name' is the type's, 'type' what it stands for
    IMPORT,         // 'name' is the package, 'member' the name imported or "*"
};

enum class always_kind {
    PLAIN,
    COMB,
    FF,
    LATCH,
};

struct item {
    item_kind kind = item_kind::DECL;
    location loc;
    decl *declaration = nullptr;
    parameter *param = nullptr;
    expr *target = nullptr; // ASSIGN
    expr *value = nullptr;
    std::span<event> events; // ALWAYS; empty with 'is_star' for @*
    bool is_star = false;
    stmt *body = nullptr; // ALWAYS, INITIAL
    instance *inst = nullptr;
    routine *sub = nullptr;
    std::string_view name;    // GENVAR, TYPEDEF, IMPORT
    std::string_view member;  // IMPORT
    type_ref *type = nullptr; // TYPEDEF
    always_kind flavour = always_kind::PLAIN;
    // GENERATE_IF: 'value' is the condition. GENERATE_FOR: 'loop' holds start, test and step.
    stmt *loop = nullptr;
    generate_block *then_block = nullptr; // also the loop's and the bare block's body
    generate_block *else_block = nullptr;
};

struct package_decl {
    std::string_view name;
    location loc;
    std::span<item> items;
};

struct module_decl {
    std::string_view name;
    location loc;
    std::span<std::string_view> port_order;
    std::span<item> items;
    bool is_sv = false;                // from a .sv file
    bool has_no_implicit_nets = false; // after `default_nettype none
};

} // namespace hb::verilog
