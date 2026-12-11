// ir.hpp - typed IR for the subset M2 lowers and emits. Front-end agnostic (docs/PLAN.md section
// 2): any front end lowers into it and any emitter reads from it. `type::width_expr` holds a
// generic-dependent width symbolically. SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace hb::ir
{

struct type {
    int width = 1; // 1 = scalar logic; >1 = logic [width-1:0]
    bool is_signed = false;
    // Non-empty exactly for a named enumeration type (`enum_type` is in the module's `enum_types`):
    // this is that type's name, declared with 'typedef enum'. `width` and `is_signed` still hold
    // its encoding width (always unsigned).
    std::string_view enum_type_name;
    // 0: a plain scalar/vector. >0: an unpacked array of this many elements, each with the same
    // width/sign/enum type (the "memory" shape; docs/PLAN.md: "memories stay unpacked").
    int array_depth = 0;
    // Non-empty exactly for a named record type (`record_type` is in the module's `record_types`).
    // Then the other fields are meaningless: the shape comes entirely from record_type's field
    // list.
    std::string_view record_type_name;
    // Non-empty when this width depends on a generic: the exact SV text for the high bit
    // index, e.g. "WIDTH-1", emitted instead of a folded literal. resolve_operand_info
    // refuses such operands for helpers that would bake a literal one in instead.
    std::string_view width_expr;
    // VHDL 'string': SV's own dynamic 'string', not 'logic [..]' -- every
    // other field above is then meaningless. Mutually exclusive with
    // `is_char` below.
    bool is_string = false;
    // VHDL 'character': SV's 'byte'; `width`/`is_signed` above still hold
    // its plain 8-bit unsigned encoding. Mutually exclusive with
    // `is_string` above.
    bool is_char = false;
};

// One 'type <name> is (<literal>, ...);' declaration, carried so the emitter can render its SV
// 'typedef enum'. `literals` are in declaration order, which is also the encoding order: the first
// literal is 0.
struct enum_type {
    std::string_view name;
    int width = 1;
    std::span<std::string_view> literals;
};

// One entity 'generic' (docs/CHECKLIST.md M4): a real SV 'parameter', not folded to a literal (see
// `type::width_expr`), so a design sized by one stays parameterizable. `default_value` is its
// folded decimal text; a generic with no default is rejected during lowering.
struct generic {
    std::string_view name;
    std::string_view default_value;
    // True for a VHDL 'boolean' generic (default_value then "0"/"1"):
    // emitted as 'parameter bit', not the usual 'parameter int'.
    bool is_boolean = false;
};

// One field of a record type, in declaration order (also SV packed
// struct declaration order: VHDL records have no defined bit layout
// beyond field order, which this preserves exactly).
struct record_field {
    std::string_view name;
    type kind;
};

// One 'type <name> is record ... end record;' declaration, carried into
// the IR so the emitter can render its SV 'typedef struct packed'.
struct record_type {
    std::string_view name;
    std::span<record_field> fields;
};

enum class port_dir : std::uint8_t {
    input,
    output,
    inout,
};

struct port {
    std::string_view name;
    port_dir dir = port_dir::input;
    type kind;
};

struct expr; // signal's own init_values holds pointers to it; see expr's full definition below

struct signal {
    std::string_view name;
    type kind;
    // Non-empty when the source gave an array-typed memory an initial value: one lowered
    // literal per element, emitted as an SV unpacked-array initializer. A scalar's own
    // initial value is a separate, pre-existing gap, not carried here.
    std::span<expr *> init_values;
};

// Operators, named independently of any front end's token spellings.
enum class binary_op : std::uint8_t {
    add,
    sub,
    mul,
    div,
    rem, // SV has only one "%"-shaped operator, matching VHDL 'rem' (sign of the left operand);
         // VHDL 'mod' (sign of the *right* operand) has no direct equivalent and is expanded
         // into a floor-mod correction built from 'rem' during lowering, not represented here
    shl, // numeric_std shift_left: always logical (fills with '0'), same for signed and unsigned
    shr, // numeric_std shift_right: emitted as SV's '>>>', which is arithmetic (sign-filling) for
         // a $signed(..)-wrapped operand and plain logical otherwise -- exactly shift_right's
         // signed/unsigned distinction, with no separate operator needed for the unsigned case
    concat,
    eq,
    neq,
    lt,
    lte,
    gt,
    gte,
    logical_and,
    logical_or,
    logical_xor,
    logical_nand,
    logical_nor,
    logical_xnor,
};

enum class unary_op : std::uint8_t {
    logical_not,
    negate, // unary '-'
};

enum class expr_kind : std::uint8_t {
    name,             // a reference to a port or signal
    bit_const,        // a single mapped bit value: "0", "1", "x" or "z"
    int_const,        // a decimal integer, as digits (no underscores)
    bit_vector_const, // mapped bit values, MSB first, no separators, e.g. "01xz"
    string_const,     // a VHDL string literal's own unescaped text, rendered as an SV string
                      // literal (docs/CHECKLIST.md M4's "NEORV32 whole core")
    fill,             // VHDL (others => a): replicate a's value across the target width
    unary,
    binary,
    signed_cast, // VHDL signed(a): reinterpret a's bits as two's-complement for arithmetic,
                 // emitted as SV's $signed(a) (unlike unsigned(..), which is a no-op passthrough:
                 // a plain, undeclared-signed SV value already behaves as unsigned)
    replicate,   // {count{a}}: a's value repeated count times, e.g. for sign/zero extension
    slice,       // a[hi:lo] (a[hi] when hi == lo)
    cond,        // a ? b : c; see lower.cpp's lower_mod for why this exists
    index,       // a[b]: an array element read, b an arbitrary expression (unlike slice, whose
                 // bounds are always known constants)
    field,       // a.text: a record field read
    call,        // text(args...): a call to a user-declared function (docs/CHECKLIST.md M4's
                 // "subprograms") -- never a built-in operation, which always lowers straight to
                 // one of this enum's other, more specific kinds instead.
    record_construct, // a record-typed package constant's own value (docs/CHECKLIST.md M4's
                      // "NEORV32 whole core"); field_names[i] names args[i]'s own field.
};

struct expr {
    expr_kind kind = expr_kind::name;
    std::string_view text; // name: the signal/port name; *_const: the value digits; field: the
                           // field name; call: the function name
    unary_op uop = unary_op::logical_not;
    binary_op bop = binary_op::add;
    expr *a = nullptr; // unary/signed_cast: operand; binary: lhs; fill/replicate: the value; cond:
                       // condition; index: the array; field: the record
    expr *b = nullptr; // binary: rhs; cond: the value when true; index: the index expression
    expr *c = nullptr; // cond: the value when false
    int replicate_count = 0;                 // replicate: how many copies
    int slice_hi = 0;                        // slice: high bit index
    int slice_lo = 0;                        // slice: low bit index
    std::span<expr *> args;                  // call: argument list; record_construct: value list
    std::span<std::string_view> field_names; // record_construct only, parallel to 'args'
};

struct stmt; // if_branch/case_choice hold pointers to stmt, so a full definition isn't needed yet

enum class stmt_kind : std::uint8_t {
    assign,
    if_stmt,
    case_stmt,
    assert_stmt, // see severity_level and stmt's own assert_* fields
    return_stmt, // a function body's own 'return <expr>;' (docs/CHECKLIST.md M4's
                 // "subprograms"); 'value' holds the returned expression, emitted as SV's own
                 // 'return' statement unchanged.
};

// VHDL's four predefined severity levels (docs/CHECKLIST.md M4), mapped
// to SV's own severity-keyed system functions by the emitter: note ->
// $info, warning -> $warning, error -> $error, failure -> $fatal(1, ..).
enum class severity_level : std::uint8_t {
    note,
    warning,
    error,
    failure,
};

struct if_branch {
    expr *condition = nullptr; // nullptr only for the trailing 'else'
    std::span<stmt *> body;
};

// One alternative of a case statement. `values` is empty exactly when
// `is_others` is set (emitted as SV's 'default').
struct case_choice {
    std::span<expr *> values;
    bool is_others = false;
    std::span<stmt *> body;
};

struct stmt {
    stmt_kind kind = stmt_kind::assign;
    std::string_view target; // assign: the target signal/port/variable name
    // assign: use blocking '=' even inside a clocked process, matching
    // VHDL variable semantics (the new value is visible immediately) and
    // the read-after-write shadow snapshots the comb lowering inserts.
    bool is_variable = false;
    expr *index = nullptr;         // assign: non-null for an array element target, 'target(index)'
    std::string_view field;        // assign: non-empty for a record field target, 'target.field'
    expr *value = nullptr;         // assign: the right-hand side; return_stmt: the returned value
    std::span<if_branch> branches; // if_stmt
    expr *selector = nullptr;      // case_stmt: the selector expression
    std::span<case_choice> cases;  // case_stmt
    // assert_stmt only: 'value' above holds the condition.
    std::string_view assert_message; // already resolved to its final text (the source's own
                                     // 'report' string, or VHDL's default "Assertion violation.")
    severity_level assert_severity = severity_level::error;
};

struct concurrent_assign {
    std::string_view target;
    expr *index = nullptr;  // non-null for an array element target, 'target(index)'
    std::string_view field; // non-empty for a record field target, 'target.field'
    expr *value = nullptr;
};

enum class clock_edge : std::uint8_t {
    pos,
    neg,
};

enum class process_kind : std::uint8_t {
    comb,
    ff,
};

struct process {
    process_kind kind = process_kind::comb;
    std::string_view clock;            // ff only
    clock_edge edge = clock_edge::pos; // ff only
    std::span<stmt *> body;
};

// One item of an instance's generic or port map: the submodule's own name and the lowered actual
// connected to it. `actual` is null exactly for an 'open' port (see sv_emitter.cpp's
// emit_instance); lowering rejects null generics.
struct connection {
    std::string_view name;
    expr *actual = nullptr;
};

// A direct entity instantiation; `module_name` is also the emitted SV module name. `generics`
// lists only the source's 'generic map' entries (an omitted one uses the parameter default).
// `ports` covers every submodule port, each connected or 'open' (`actual == nullptr`).
struct instance {
    std::string_view label;
    std::string_view module_name;
    std::span<connection> generics;
    std::span<connection> ports;
};

// One parameter of a user-declared function (docs/CHECKLIST.md M4's
// "subprograms"); always 'input'-like (a VHDL function parameter's mode
// is always 'in'), so unlike `port` this has no direction field at all.
struct param {
    std::string_view name;
    type kind;
};

// A 'function <name> (<params>) return <type> ... end;' declaration, rendered as a separate
// SV 'function'. Its locals stay inside its own body, unlike a process's own (hoisted to
// module scope), matching SV 'automatic' and VHDL per-call scoping.
struct function {
    std::string_view name;
    std::span<param> params;
    type return_type;
    std::span<signal> locals;
    std::span<stmt *> body;
};

struct module {
    std::string_view name;
    std::span<generic> generics;
    std::span<port> ports;
    std::span<signal> signals;
    std::span<enum_type> enum_types;
    std::span<record_type> record_types;
    std::span<function> functions;
    std::span<concurrent_assign> assigns;
    std::span<process> processes;
    std::span<instance> instances;
};

} // namespace hb::ir
