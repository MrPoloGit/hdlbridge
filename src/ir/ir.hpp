// ir.hpp - typed intermediate representation for the subset M2 lowers
// and emits: modules with ports, signals, concurrent assignments and
// clocked/combinational processes built from assignment, 'if' and 'case'.
// Front-end agnostic (docs/PLAN.md section 2): any front end lowers into
// this same tree, and any emitter reads from it. A width is usually a
// constant integer; `type::width_expr` holds a generic-dependent one
// symbolically instead (M4's "generics" bullet), for the one shape that
// supports.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace hb::ir
{

struct type {
    int width = 1; // 1 = scalar logic; >1 = logic [width-1:0]
    bool is_signed = false;
    // Non-empty exactly when this is a named enumeration type (its
    // `enum_type` is in the owning module's `enum_types`): then this is
    // that type's own name, declared with a 'typedef enum', not a plain
    // 'logic'/'logic [width-1:0]' -- `width` and `is_signed` still hold
    // its encoding's width (always unsigned) for anything that needs it.
    std::string_view enum_type_name;
    // 0: a plain scalar/vector. >0: an unpacked array of this many
    // elements, each of this same `width`/`is_signed`/`enum_type_name`
    // (e.g. 'logic [width-1:0] name [0:array_depth-1]') -- the common
    // "memory" shape (docs/PLAN.md: "memories stay unpacked").
    int array_depth = 0;
    // Non-empty exactly when this is a named record type (its
    // `record_type` is in the owning module's `record_types`): then
    // every other field here is meaningless for the aggregate itself --
    // its shape comes entirely from record_type's own field list.
    std::string_view record_type_name;
    // Non-empty exactly when this width is generic-dependent
    // (docs/PLAN.md's 'generic-width: keep' default): the exact SV text
    // for the high bit index to emit instead of a folded 'width - 1'
    // literal, e.g. "WIDTH-1" for a module `generic (WIDTH : integer :=
    // 8)` sizing a vector as "std_logic_vector(WIDTH-1 downto 0)" --
    // `width` above still holds a real number (resolved from the
    // generic's default) for hdlbridge's own internal use, but a value
    // with this set must never reach emitted text as a plain number; see
    // lower.cpp's lowerer::resolve_operand_info, which refuses it as an
    // operand to the few arithmetic helpers (resize, rotate, the signed
    // abs() cast) that would otherwise have to bake one in.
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

// One 'type <name> is (<literal>, ...);' declaration, carried into the
// IR so the emitter can render its SV 'typedef enum'. `literals` is in
// declaration order, which is also VHDL's (and SV's, given no explicit
// values) encoding order: the first literal is 0.
struct enum_type {
    std::string_view name;
    int width = 1;
    std::span<std::string_view> literals;
};

// One entity 'generic' (docs/CHECKLIST.md M4): a real SV 'parameter',
// not folded away into a literal like a package constant is -- see
// `type::width_expr` -- so a design that sizes a port or signal from one
// stays genuinely parameterizable in the generated SV.
// `default_value` is its default's folded decimal text (always present:
// a generic with no default is rejected during lowering, since no
// module instancing exists yet to supply one otherwise).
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
    // Non-empty exactly when `kind.array_depth > 0` and the source gave
    // this memory an initial value (docs/CHECKLIST.md M4 "memory init"):
    // one already-lowered literal per element, in declaration order,
    // rendered as SV's own unpacked-array literal initializer. A
    // scalar/vector signal's own initial value, if the source gave one,
    // is a separate, pre-existing scope boundary (not carried into the
    // output at all) that this field has no part in.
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

// One item of an instance's generic or port map: the submodule's own
// generic/port name, and the lowered actual expression connected to it
// (null exactly for an 'open' port -- see sv_emitter.cpp's emit_instance
// for how that's rendered; meaningless for a generic connection, which
// lowering rejects).
struct connection {
    std::string_view name;
    expr *actual = nullptr;
};

// A direct entity instantiation ('label : entity work.sub port map (
// ... );', docs/CHECKLIST.md M4): `module_name` is the instantiated
// entity's name, which is also the name of the SV module this project's
// own emitter gives it elsewhere, so the two always match for a design
// converted whole. Only the generics actually given in the source's
// 'generic map' are listed in `generics` (an omitted one falls back to
// the submodule's own declared parameter default, exactly matching
// VHDL's own generic-default semantics, so leaving it out here is
// correct, not incomplete); `ports` always covers every one of the
// submodule's ports (lowering requires this), each either connected or
// explicitly left unconnected ('open', `connection::actual == nullptr`).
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

// A 'function <name> (<params>) return <type> ... end;' declaration,
// rendered as a genuinely separate SV 'function' (docs/CHECKLIST.md M4's
// "subprograms"): `params` become its own input arguments, `return_type`
// its own return type, `locals` its own local variable declarations
// (unlike a process-local variable, which this project hoists to module
// scope -- see lower.cpp's lower_process -- a function's own locals stay
// genuinely local to it, declared inside its own body, matching SV's
// `automatic` function semantics and real VHDL's own per-call scoping
// alike), and `body` its own statements, reusing the exact same `stmt`
// shape (down to a function-only `return_stmt`) a process's own body
// already uses.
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
