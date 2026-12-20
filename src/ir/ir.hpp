// ir.hpp - typed IR for the subset M2 lowers and emits. Front-end agnostic (docs/PLAN.md section
// 2): any front end lowers into it and any emitter reads from it. `type::width_expr` holds a
// generic-dependent width symbolically. SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::ir
{

struct expr; // defined below; several declarations only hold pointers to it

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
    // An array's declared index range, kept so SV indexes it as VHDL does. The expressions
    // are set when a bound depends on a generic.
    int array_left = 0;
    int array_right = 0;
    const expr *array_left_expr = nullptr;
    const expr *array_right_expr = nullptr;
    // As declared: the numbers can't say, when a generic leaves only one element.
    bool array_descending = false;
    int low = 0;                         // a vector's declared low bound
    bool is_vector = false;              // declared with a range, even one bit wide
    const expr *width_hi_expr = nullptr; // set, with width_lo_expr, for bounds that are
    const expr *width_lo_expr = nullptr; // general expressions of generics
    bool is_numeric = false;             // declared 'unsigned' or 'signed'
};

// One 'type <name> is (<literal>, ...);' declaration, carried so the emitter can render its SV
// 'typedef enum'. `literals` are in declaration order, which is also the encoding order: the first
// literal is 0.
struct enum_type {
    std::string_view name;
    int width = 1;
    std::span<std::string_view> literals;
    // NOLINTNEXTLINE(readability-redundant-member-init): else aggregate init warns
    std::span<std::string_view> values = {}; // each literal's encoding; empty: 0, 1, 2, ..
};

// One entity 'generic' (docs/CHECKLIST.md M4): a real SV 'parameter', not folded to a literal (see
// `type::width_expr`), so a design sized by one stays parameterizable. `default_value` is its
// folded decimal text; a generic with no default is rejected during lowering.
struct generic {
    std::string_view name;
    std::string_view default_value; // empty: none, so every instantiation must supply one
    expr *default_expr = nullptr;   // set when the default names an earlier generic
    // True for a VHDL 'boolean' generic (default_value then "0"/"1"):
    // emitted as 'parameter bit', not the usual 'parameter int'.
    bool is_boolean = false;
    bool is_string = false; // a VHDL 'string' generic: 'parameter string'
    bool is_typed = false;  // a bit or vector generic: its type is 'kind'
    type kind;
    int line = 0; // in the source, to place its comments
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
    // How many localparams and functions were declared first: its widths may use them.
    std::size_t after_localparams = 0;
    std::size_t after_functions = 0;
};

enum class port_dir : std::uint8_t {
    INPUT,
    OUTPUT,
    INOUT,
};

struct port {
    std::string_view name;
    port_dir dir = port_dir::INPUT;
    type kind;
    int line = 0; // in the source, to place its comments
    // An output's initial value; only the Verilog front end sets it.
    const expr *init = nullptr;
};

struct expr; // signal's own init_values holds pointers to it; see expr's full definition below

struct signal {
    std::string_view name;
    type kind;
    // Non-empty when the source gave an array-typed memory an initial value: one lowered
    // literal per element, emitted as an SV unpacked-array initializer. A scalar's own
    // initial value is a separate, pre-existing gap, not carried here.
    std::span<expr *> init_values;
    int line = 0; // in the source, to place its comments
};

// Operators, named independently of any front end's token spellings.
enum class binary_op : std::uint8_t {
    ADD,
    SUB,
    MUL,
    DIV,
    REM, // SV has only one "%"-shaped operator, matching VHDL 'rem' (sign of the left operand);
         // VHDL 'mod' (sign of the *right* operand) has no direct equivalent and is expanded
         // into a floor-mod correction built from 'rem' during lowering, not represented here
    SHL, // numeric_std shift_left: always logical (fills with '0'), same for signed and unsigned
    SHR, // numeric_std shift_right: emitted as SV's '>>>', which is arithmetic (sign-filling) for
         // a $signed(..)-wrapped operand and plain logical otherwise -- exactly shift_right's
         // signed/unsigned distinction, with no separate operator needed for the unsigned case
    SHR_ZERO, // Verilog's '>>': zeros come in, whatever the operand's sign
    CONCAT,
    EQ,
    NEQ,
    LT,
    LTE,
    GT,
    GTE,
    LOGICAL_AND,
    LOGICAL_OR,
    LOGICAL_XOR,
    LOGICAL_NAND,
    LOGICAL_NOR,
    LOGICAL_XNOR,
    POW, // '**', kept only where a generic-dependent value must stay symbolic
};

enum class unary_op : std::uint8_t {
    LOGICAL_NOT,
    NEGATE,     // unary '-'
    REDUCE_AND, // one bit from all of the operand's bits (Verilog '&a', '|a', '^a')
    REDUCE_OR,
    REDUCE_XOR,
};

enum class expr_kind : std::uint8_t {
    NAME,             // a reference to a port or signal
    BIT_CONST,        // a single mapped bit value: "0", "1", "x" or "z"
    INT_CONST,        // a decimal integer, as digits (no underscores)
    BIT_VECTOR_CONST, // mapped bit values, MSB first, no separators, e.g. "01xz"
    STRING_CONST,     // a VHDL string literal's own unescaped text, rendered as an SV string
                      // literal (docs/CHECKLIST.md M4's "NEORV32 whole core")
    FILL,             // VHDL (others => a): replicate a's value across the target width
    UNARY,
    BINARY,
    SIGNED_CAST, // VHDL signed(a): reinterpret a's bits as two's-complement for arithmetic,
                 // emitted as SV's $signed(a) (unlike unsigned(..), which is a no-op passthrough:
                 // a plain, undeclared-signed SV value already behaves as unsigned)
    SIZE_CAST,   // text'(a): a's value at the width 'text', as SV's size cast
    REPLICATE,   // {count{a}}: a's value repeated count times (or `b` times, if set), e.g. for
                 // sign/zero extension
    SLICE,       // a[hi:lo] (a[hi] when hi == lo)
    COND,        // a ? b : c; see lower.cpp's lower_mod for why this exists
    INDEX,       // a[b]: an array element read, b an arbitrary expression (unlike slice, whose
                 // bounds are always known constants)
    FIELD,       // a.text: a record field read
    CALL,        // text(args...): a call to a user-declared function (docs/CHECKLIST.md M4's
                 // "subprograms") -- never a built-in operation, which always lowers straight to
                 // one of this enum's other, more specific kinds instead.
    RECORD_CONSTRUCT, // a record-typed package constant's own value (docs/CHECKLIST.md M4's
                      // "NEORV32 whole core"); field_names[i] names args[i]'s own field, and
                      // `text` the record type.
    PATTERN,          // SV's "'{..}": positional if `keys` is empty, else 'key: value' with a null
                      // key meaning 'default; `text` names the record type, if it is one
    RESIZE,           // a at 'width' bits: cut to the low bits, or extended by a's sign bit when
                      // this node is_signed and by zeros otherwise
};

struct expr {
    expr_kind kind = expr_kind::NAME;
    std::string_view text; // name: the signal/port name; *_const: the value digits; field: the
                           // field name; call: the function name
    unary_op uop = unary_op::LOGICAL_NOT;
    binary_op bop = binary_op::ADD;
    expr *a = nullptr; // unary/signed_cast: operand; binary: lhs; fill/replicate: the value; cond:
                       // condition; index: the array; field: the record
    expr *b = nullptr; // binary: rhs; cond: the value when true; index: the index expression
    expr *c = nullptr; // cond: the value when false
    int replicate_count = 0;                 // replicate: how many copies
    int slice_hi = 0;                        // slice: high bit index
    int slice_lo = 0;                        // slice: low bit index
    expr *slice_hi_expr = nullptr;           // slice: set, with slice_lo_expr, when a bound
    expr *slice_lo_expr = nullptr;           // depends on a generic; emitted instead of the above
    int indexed_width = 0;                   // slice: if > 0, 'a[slice_lo_expr +: indexed_width]'
    expr *indexed_width_expr = nullptr;      // the same, for a width that depends on a generic
    std::span<expr *> args;                  // call: argument list; record_construct: value list
    std::span<std::string_view> field_names; // record_construct only, parallel to 'args'
    std::span<expr *> keys;                  // pattern only, parallel to 'args'
    // Set by the Verilog front end on every expression, so an emitter needs no type rules of its
    // own. 'width' is 0 from the VHDL front end, which leaves widths to the output language.
    int width = 0;
    bool is_signed = false;           // how the bits are read by this node's own operation
    const expr *width_expr = nullptr; // set when 'width' depends on a generic
};

struct stmt; // if_branch/case_choice hold pointers to stmt, so a full definition isn't needed yet
struct procedure;
struct procedure;

enum class stmt_kind : std::uint8_t {
    ASSIGN,
    IF_STMT,
    CASE_STMT,
    ASSERT_STMT, // see severity_level and stmt's own assert_* fields
    FOR_LOOP,    // a real SV 'for', used only where the body leaves it early
    LOOP_BREAK,
    LOOP_CONTINUE,
    RETURN_STMT,    // a function body's own 'return <expr>;' (docs/CHECKLIST.md M4's
                    // "subprograms"); 'value' holds the returned expression, emitted as SV's own
                    // 'return' statement unchanged.
    PROCEDURE_CALL, // of a process's procedure; 'called', with 'body' its body for analysis
    WHILE_LOOP,     // 'body' while 'value' holds; only the Verilog front end makes one
};

// VHDL's four predefined severity levels (docs/CHECKLIST.md M4), mapped
// to SV's own severity-keyed system functions by the emitter: note ->
// $info, warning -> $warning, error -> $error, failure -> $fatal(1, ..).
enum class severity_level : std::uint8_t {
    NOTE,
    WARNING,
    ERROR,
    FAILURE,
};

struct if_branch {
    expr *condition = nullptr; // nullptr only for the trailing 'else'
    std::span<stmt *> body;
    int line = 0; // in the source, to place its comments
};

// One alternative of a case statement. `values` is empty exactly when
// `is_others` is set (emitted as SV's 'default').
struct case_choice {
    std::span<expr *> values;
    bool is_others = false;
    std::span<stmt *> body;
    int line = 0; // in the source, to place its comments
};

struct stmt {
    stmt_kind kind = stmt_kind::ASSIGN;
    std::string_view target; // assign: the target signal/port/variable name
    // assign: use blocking '=' even inside a clocked process, matching
    // VHDL variable semantics (the new value is visible immediately) and
    // the read-after-write shadow snapshots the comb lowering inserts.
    bool is_variable = false;
    expr *index = nullptr;         // assign: non-null for an array element target, 'target(index)'
    std::string_view field;        // assign: non-empty for a record field target, 'target.field'
    expr *target_expr = nullptr;   // assign: replaces the three above for a deeper target
    expr *value = nullptr;         // assign: the right-hand side; return_stmt: the returned value
    std::span<if_branch> branches; // if_stmt
    expr *selector = nullptr;      // case_stmt: the selector expression
    std::span<case_choice> cases;  // case_stmt
    bool is_matching = false;      // case_stmt: '-' in a choice matches any bit (VHDL 'case?')
    // case_stmt: the selector is an enumeration whose bits can hold more than its literals.
    bool has_spare_codes = false;
    bool is_unique = false; // case_stmt: SV 'unique case', set only where it is certainly true
    // assert_stmt only: 'value' above holds the condition.
    std::string_view assert_message; // already resolved to its final text (the source's own
                                     // 'report' string, or VHDL's default "Assertion violation.")
    std::span<expr *> assert_args;   // set: 'assert_message' is a format string for these
    severity_level assert_severity = severity_level::ERROR;
    // for_loop only: 'loop_var' runs from 'loop_first' to 'loop_last' over 'body'.
    std::string_view loop_var;
    bool loop_ascending = true;
    int loop_first = 0;
    int loop_last = 0;
    expr *loop_first_expr = nullptr; // set instead of the numbers when a generic decides
    expr *loop_last_expr = nullptr;
    // procedure_call only. 'body' is the procedure's own, shared, so analysis sees its effect.
    procedure *called = nullptr;
    std::span<expr *> call_args;
    std::span<stmt *> body;
    int line = 0; // in the source, to place its comments
};

struct concurrent_assign {
    std::string_view target;
    expr *index = nullptr;  // non-null for an array element target, 'target(index)'
    std::string_view field; // non-empty for a record field target, 'target.field'
    expr *value = nullptr;
    expr *target_expr = nullptr; // replaces target/index/field for a deeper target
    int line = 0;                // in the source, to place its comments
};

enum class clock_edge : std::uint8_t {
    POS,
    NEG,
};

enum class process_kind : std::uint8_t {
    COMB,
    LATCH, // unclocked, but some path leaves a signal as it was
    FF,
};

// A signal that acts on a clocked process without waiting for the clock: 'pos' is active high.
struct async_control {
    std::string_view signal;
    clock_edge edge = clock_edge::POS;
};

struct process {
    process_kind kind = process_kind::COMB;
    std::string_view clock;            // ff only
    clock_edge edge = clock_edge::POS; // ff only
    std::span<async_control> resets;   // ff only; the body's leading branches test these
    // Variables that must be declared inside the block: their names are taken outside it.
    std::span<signal> locals;
    std::span<procedure *> procedures; // declared after 'locals', each before its callers
    std::span<stmt *> body;
    int line = 0;       // in the source, to place its comments
    int clock_line = 0; // ff only: of the clock test, when no statement is left for it
    // A 'read-after-write' copy, written 'always @*': Verilator 5 misorders it as 'always_comb'.
    bool is_copy = false;
};

// One item of an instance's generic or port map: the submodule's own name and the lowered actual
// connected to it. `actual` is null exactly for an 'open' port (see sv_emitter.cpp's
// emit_instance); lowering rejects null generics.
struct connection {
    std::string_view name;
    expr *actual = nullptr;
    port_dir dir = port_dir::INPUT; // of a port connection: the submodule's own direction
    // Of a port connection: the submodule's port type when it is a record or an array, else
    // empty. An 'open' or constant actual does not say, and a split port needs to.
    type port_kind = {};
};

// A direct entity instantiation; `module_name` is also the emitted SV module name. `generics`
// lists only the source's 'generic map' entries (an omitted one uses the parameter default).
// `ports` covers every submodule port, each connected or 'open' (`actual == nullptr`).
struct instance {
    std::string_view label;
    std::string_view module_name;
    std::span<connection> generics;
    std::span<connection> ports;
    int line = 0; // in the source, to place its comments
};

// One parameter of a user-declared function (docs/CHECKLIST.md M4's
// "subprograms"); always 'input'-like (a VHDL function parameter's mode
// is always 'in'), so unlike `port` this has no direction field at all.
struct param {
    std::string_view name;
    type kind;
    port_dir dir = port_dir::INPUT; // a procedure's may be an output; a function's never is
    // A module signal a Verilog function reads, passed in under the signal's own name.
    bool is_signal_read = false;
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
    bool narrows = false; // made by lowering, and drops argument bits on purpose
};

// A procedure declared inside the process that calls it, so that it reads and writes that
// process's signals and variables directly. Only the Verilog front end makes one.
struct procedure {
    std::string_view name;
    std::span<param> params;
    std::span<signal> locals;
    std::span<stmt *> body;
};

// An architecture-local 'constant', emitted as an SV 'localparam'. `function_index` is how many
// of the module's functions precede it, so declarations keep their dependency order.
struct localparam {
    std::string_view name;
    type kind;
    expr *value = nullptr;
    std::size_t function_index = 0;
    int line = 0; // in the source, to place its comments
};

// A VHDL package's enumeration and record types, emitted as one SV package so that every module
// using them, and the ports connecting those modules, mean the same type.
struct type_package {
    std::string_view name;
    std::span<enum_type> enum_types;
    std::span<record_type> record_types;
};

struct generate;

// The declarations and concurrent statements of a module, or of one generate block.
struct region {
    std::span<function> functions; // only Verilog output: helpers a generate block's constants need
    std::span<signal> signals;
    std::span<localparam> localparams;
    std::span<concurrent_assign> assigns;
    std::span<process> processes;
    std::span<instance> instances;
    std::span<generate *> generates;
    // Conditions on widths only elaboration knows; the conversion is wrong if one is false.
    std::span<expr *> width_checks;
};

// One arm of a generate: a null 'condition' is the 'else' (or the whole, unconditional block).
struct generate_arm {
    expr *condition = nullptr;
    region body;
    // NOLINTNEXTLINE(readability-redundant-member-init): else aggregate init warns
    std::string_view label = {}; // set where the source names this arm differently
};

struct generate {
    std::string_view label;
    std::span<generate_arm> arms;
    // Non-empty for a 'for' generate: 'arms' is then its one body, repeated per 'genvar' value.
    std::string_view genvar;
    expr *first = nullptr;
    expr *last = nullptr;
    bool ascending = true;
    int line = 0; // in the source, to place its comments
};

struct module : region {
    std::string_view name;
    std::span<std::string_view> imports; // type packages to 'import <name>::*'
    std::span<generic> generics;
    std::span<port> ports;
    std::span<enum_type> enum_types;
    std::span<record_type> record_types;
    std::span<function> functions;
    // Conditions that held for the generic values this module was converted with. Its structure
    // (unrolled loops) is wrong otherwise, so elaboration must fail if one is false.
    std::span<expr *> elaboration_checks;
    int architecture_line = 0;
    int line = 0; // in the source, to place its comments
    // Set for Verilog sources: 'a' and 'A' are two names, where VHDL has one.
    bool is_case_sensitive = false;
};

// Trees built from others share their nodes (types keep their bounds as const), and an edit
// copies a node first, so the const is only dropped to store a pointer.
inline expr *shared(const expr *e)
{
    return const_cast<expr *>(e); // NOLINT(cppcoreguidelines-pro-type-const-cast)
}

} // namespace hb::ir
