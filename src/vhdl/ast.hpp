// ast.hpp - VHDL syntax tree for entities, architectures, ports, signals,
// process-local variables, concurrent and sequential statements (signal
// and variable assignment, 'if', 'case', 'wait until'), and the
// expressions M2's statements need, plus an entity's own integer
// 'generic' clause (M4). Most other declaration kinds and everything
// else arrive in later milestones; see docs/CHECKLIST.md.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace hb::vhdl
{

struct expr; // constant_decl holds a pointer to one; see expr's own definition below

enum class port_mode : std::uint8_t {
    in_mode,
    out_mode,
    inout_mode,
    buffer_mode,
    linkage_mode,
};

// A type mark plus its constraint, if any. `constraint_text` is the raw
// source text (e.g. "(7 downto 0)") for diagnostics and as a fallback;
// `has_constant_range` is set when the constraint is the simple, common
// "(<bound> downto|to <bound>)" shape, which is all M2/M4's IR lowering
// can turn into a width. A <bound> is either a decimal literal or a
// package-constant name with an optional "+ N"/"- N" offset; anything
// else (a generic-dependent expression) needs constant evaluation that
// arrives with generics later in M4.
struct subtype_indication {
    std::string_view name;
    int line = 0; // of the type-mark name, for type-error diagnostics
    int column = 0;
    std::string_view constraint_text;
    bool has_constant_range = false;
    bool ascending = false; // true for "to", false for "downto"
    // The two bounds in source order: for "N downto M", first_bound=N
    // (the high index); for "N to M", first_bound=N (the low index).
    // Width is |first_bound - second_bound| + 1 either way. When
    // `first_bound_name` (resp. `second_bound_name`) is non-empty, the
    // bound is that package constant's resolved value plus `first_bound`
    // (resp. `second_bound`) as an offset, not a literal value itself;
    // lowering resolves the name against the constants visible where
    // this subtype indication appears.
    int first_bound = 0;
    int second_bound = 0;
    std::string_view first_bound_name;
    int first_bound_line = 0;
    int first_bound_column = 0;
    std::string_view second_bound_name;
    int second_bound_line = 0;
    int second_bound_column = 0;
    // Non-empty exactly for '<base>'length [+N|-N]' as `first_bound`
    // (e.g. 'd'length-1 downto 0'): resolved only once lowering knows
    // '<base>''s own width, see lower.cpp's lower_function_specialization.
    // Mutually exclusive with `first_bound_name` (always empty here).
    std::string_view first_bound_attribute_base;
    // Set for VHDL's *other* range shape, a scalar type's unparenthesized
    // 'range <low> to|downto <high>' (e.g. 'natural range 0 to 2'), never
    // used for `has_constant_range`'s own bound fields above: never
    // enforced, same "no range check attempted" stance integer/natural/
    // positive already take with no constraint at all.
    bool has_scalar_range = false;
    // Non-empty for a 'string' subtype's low bound shaped
    // '<name>'length [+|-|*|/ N]' (lower_subtype resolves the declared
    // length to pre-size the SV string). `has_constant_range` stays
    // false for this shape, so vector/array bound resolution is unaware.
    std::string_view string_length_base;
    char string_length_op = '\0';  // '+', '-', '*', '/', or '\0' for '<name>'length' alone
    int string_length_operand = 0; // meaningless when `string_length_op` is '\0'
};

// A 'constant' declaration, in a package declaration or body, or (not
// yet supported) a local one. `value` is null for a deferred constant
// (declared without a value in a package declaration, defined in the
// package body); the only supported constant type so far is a plain
// integer (`integer`, `natural`, `positive`), so `type` is parsed but not
// otherwise checked yet.
struct constant_decl {
    std::string_view name;
    subtype_indication type;
    expr *value = nullptr;
    int line = 0;
    int column = 0;
};

// One 'name : type [:= default]' entry of an entity's 'generic ( ... );'
// clause. Only an integer-family type (`integer`, `natural`, `positive`)
// is lowered (anything else is a clear error); `default_value` is null
// when no default was given, which lowering also rejects -- no module
// instancing exists yet (docs/CHECKLIST.md's next M4 bullet) to supply
// one otherwise.
struct generic_decl {
    std::string_view name;
    subtype_indication type;
    expr *default_value = nullptr;
    int line = 0;
    int column = 0;
};

// One `use <library>.<rest...>;` context-clause item, as recorded on the
// entity or architecture it applies to. `package_name` is the selected
// name right after the library name (VHDL's `use` is always at least
// `library.selected_name`); a `library` of `ieee` or `std` is the
// already-built-in `std_logic_1164`/`numeric_std` support and is not
// recorded here at all, so every `use_ref` that does appear names a
// user package this design depends on.
struct use_ref {
    std::string_view package_name;
    int line = 0;
    int column = 0;
};

struct port_decl {
    std::string_view name;
    port_mode mode = port_mode::in_mode;
    subtype_indication type;
};

struct signal_decl {
    std::string_view name;
    subtype_indication type;
    // The source's own ':=' default, if any (nullptr otherwise); parsed
    // by parse_initial_value, which also builds array_aggregate nodes.
    // Lowering only ever does anything with this when `type` resolves to
    // an array (docs/CHECKLIST.md M4's "memory init"); a scalar/vector
    // signal's own default value, though captured here, is still not
    // carried into the output at all -- a separate, pre-existing scope
    // boundary this field has no part in closing.
    expr *default_value = nullptr;
};

// A 'shared variable <name> [, <name>...] : <type> [:= <default>];'
// declaration, in an architecture's declarative part (docs/CHECKLIST.md
// M4). Same shape as signal_decl (and the same ':=' default handling,
// including an array's own element-by-element initial value), but a
// shared variable's *assignment* semantics are a plain variable's, not a
// signal's: real VHDL already requires ':=' for one (never '<=',
// rejected as a parse error by the existing, front-end-agnostic
// statement grammar, same as any other variable), so lowering needs no
// extra marking at the *statement* level at all -- only at the
// *declaration* site, to also exempt a shared variable from the
// deferred-update read-after-write shadowing a signal gets (see
// lower.cpp's run() and lower_comb_process). Declared once per
// architecture, visible to (and immediately, not deferred, updated by)
// every process in it -- the common inferred-RAM idiom this exists for.
struct shared_variable_decl {
    std::string_view name;
    subtype_indication type;
    expr *default_value = nullptr;
};

// One literal of an enumeration type, in declaration order (its position
// is its encoding: the first literal is 0, and so on).
struct enum_literal {
    std::string_view name;
    int line = 0;
    int column = 0;
};

// A 'type <name> is ...;' declaration in an architecture's declarative
// part: either an enumeration ('is (<literal>, ...)') or an array
// ('is array (<bound> to|downto <bound>) of <element>'). Records and
// every other kind of type declaration are separate, later M4 work.
// The array form's range bounds use the exact same (name, offset) shape
// as subtype_indication's own bounds (see its comment), resolved the
// same way by lowering's resolve_bound.
// One field of a record type declaration: '<name> : <type>;'.
struct record_field_decl {
    std::string_view name;
    subtype_indication type;
    int line = 0;
    int column = 0;
};

struct type_decl {
    std::string_view name;
    int line = 0;
    int column = 0;
    bool is_array = false;
    bool is_record = false;

    // Enumeration form only:
    std::span<enum_literal> literals;

    // Array form only:
    bool ascending = false; // true for "to", false for "downto"
    int first_bound = 0;
    std::string_view first_bound_name;
    int first_bound_line = 0;
    int first_bound_column = 0;
    int second_bound = 0;
    std::string_view second_bound_name;
    int second_bound_line = 0;
    int second_bound_column = 0;
    subtype_indication element_type;

    // Record form only, in declaration order:
    std::span<record_field_decl> fields;
};

// A process-local 'variable' declaration. Unlike signals, a variable's
// new value is visible to the very next statement that reads it (VHDL
// 9.3.1); lowering keeps that by always emitting blocking assignment for
// variable targets, never '<='. Scoped to the process that declares it.
struct variable_decl {
    std::string_view name;
    subtype_indication type;
};

struct entity_decl {
    std::string_view name;
    int line = 0; // of the entity name, for "no architecture"/multi-arch diagnostics
    int column = 0;
    std::span<generic_decl> generics;
    std::span<port_decl> ports;
    std::span<use_ref> used_packages; // this entity's own 'use' context clause
};

struct function_decl;  // package_decl/package_body hold spans of these; defined below
struct component_decl; // package_decl holds a span of these too; defined below

// A package declaration: 'package <name> is ... end [package] [<name>];'.
// 'constant', 'type' and 'component' declarations, and a function's own
// prototype (its body lives in the package_body), are supported;
// procedures inside a package are a separate, later bullet.
struct package_decl {
    std::string_view name;
    int line = 0; // of the package name, for "declared more than once" diagnostics
    int column = 0;
    std::span<constant_decl> constants;
    std::span<type_decl> types;
    std::span<function_decl> functions; // prototypes only (no body)
    std::span<component_decl> components;
};

// 'package body <name> is ... end [package body] [<name>];', matched to
// its package_decl by name (case-insensitively) at lowering time. Its
// constants supply values for the decl's deferred constants; its
// functions supply bodies for the decl's own prototypes.
struct package_body {
    std::string_view name;
    std::span<constant_decl> constants;
    std::span<function_decl> functions;
};

// Expressions. This covers exactly what M2's statements need: names,
// '0'/'1' and decimal literals, (others => ..) fills, concatenation,
// the relational and logical operators, and a short allow-list of
// recognized functions and attributes (rising_edge, 'event, ...).
// Arithmetic beyond +/-, numeric_std conversions beyond a transparent
// unsigned(..), and anything else without a rule here are errors raised
// during IR lowering, not here.
enum class expr_kind : std::uint8_t {
    name,
    bit_literal,
    int_literal,
    vector_literal, // a quoted literal like "0101", for a std_logic_vector/bit_vector value
    others_fill,
    unary,
    binary,
    call,
    attribute,
    cond,  // 'b when a else c', a concurrent conditional signal assignment's waveform chain;
           // see parser.cpp's parse_conditional_waveform_rest. 'c' is the next 'when'/'else' link,
           // or the chain's final (when-less) default value.
    field, // 'a.text': a record field read, 'a' the base record (one level only, not 'a.b.c')
    array_aggregate,  // '(v0, v1, ..., vn)', a positional list of (never 'others', always two or
                      // more) element values -- parsed only at parse_initial_value's own call
                      // site, a signal's own ':=' default (docs/CHECKLIST.md M4's "memory init"),
                      // not folded into the general expression grammar: nothing else in this
                      // parser needs a parenthesized list of more than one value. 'args' (reused
                      // from 'call', same shape) holds the element list, in source order.
    record_aggregate, // '(f1 => v1, f2 => v2, ...)', a record-typed constant's own value
                      // (docs/CHECKLIST.md M4's "NEORV32 whole core"). 'field_names[i]' names
                      // 'args[i]''s own field, in source order; see parse_initial_value.
    slice_read,       // '<base>(<hi> downto|to <lo>)' read as a value, distinct from the same
                // shape as an assignment target (stmt::index) or a single dynamic index/call
                // (also 'call'-shaped) -- told apart by what follows the first parenthesized
                // expression. 'a' is the base name, 'b'/'c' the two bounds (see `slice_ascending`).
};

enum class unary_op : std::uint8_t {
    logical_not,
    negate, // unary '-'; see parse_additive_expression
};

enum class binary_op : std::uint8_t {
    add,
    sub,
    mul,
    div,
    mod,
    rem,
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
    // '**' (exponentiation): only ever lowered when both sides fold to a
    // compile-time constant (a literal, generic or loop variable) --
    // see lower.cpp's lower_expr; there is no synthesizable SV operator
    // for a general runtime power, so anything else is a clear error.
    pow,
};

struct expr {
    expr_kind kind = expr_kind::name;
    int line = 0; // for "undeclared name"/"unknown function" diagnostics
    int column = 0;
    std::string_view text; // name: the identifier; bit_literal/vector_literal: the raw spelling
    unary_op uop = unary_op::logical_not;
    binary_op bop = binary_op::add;
    expr *a = nullptr;            // unary/attribute: operand; binary: lhs; others_fill: fill value;
                                  // cond: the 'when' condition; slice_read: the base name
    expr *b = nullptr;            // binary: rhs; cond: the value when the condition holds;
                                  // slice_read: the first-written bound expression
    expr *c = nullptr;            // cond: the value (or next link) when it doesn't; slice_read: the
                                  // second-written bound expression
    bool slice_ascending = false; // slice_read only: true for 'to' ('b' is the low bound), false
                                  // for 'downto' ('b' is the high bound)
    std::string_view callee;      // call: function name; attribute: attribute name (e.g. "event")
    std::span<expr *> args;       // call: argument list; record_aggregate: value list
    std::span<std::string_view> field_names; // record_aggregate only, parallel to 'args'
};

struct stmt; // if_branch/case_choice hold pointers to stmt, so a full definition isn't needed yet

enum class stmt_kind : std::uint8_t {
    assign,
    if_stmt,
    case_stmt,
    wait_until,  // 'wait until <condition>;'; see parse_wait_statement
    assert_stmt, // 'assert <condition> [report <message>] [severity <level>];'; see
                 // parse_assert_statement. Only a plain, literal 'report' string is supported (not
                 // a general string-valued expression): the overwhelmingly common case in real
                 // code, and the only shape that doesn't collide with how a bare quoted literal is
                 // otherwise always read as a std_logic_vector value (expr_kind::vector_literal)
                 // everywhere else in this grammar.
    return_stmt, // 'return <expr>;', a function body's only way to produce its result
                 // (docs/CHECKLIST.md M4's "subprograms"); see parse_return_statement. A bare
                 // 'return;' with no value, only meaningful in a procedure, isn't supported --
                 // procedures aren't either (see function_decl's own doc comment).
    for_loop,    // 'for <var> in <bound> to|downto <bound> loop ... end loop;', a *sequential*
                 // loop; always fully unrolled, like for_generate_decl. 'exit'/'next' aren't
                 // supported: the body reuses the ordinary statement dispatcher, which can't
                 // parse either, so each is a clear error rather than silently wrong unrolling.
};

// VHDL's four predefined 'severity_level' enumeration literals (from
// 'std.standard', always visible, never declared by user code), used by
// 'assert'/'report' (docs/CHECKLIST.md M4). Parsed as a plain identifier
// matched case-insensitively against these four names, not as a general
// expression -- VHDL technically allows one there too, but a literal
// severity level is how real code always writes it.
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

// One 'when' alternative of a case statement. `values` is empty exactly
// when `is_others` is set.
struct case_choice {
    std::span<expr *> values;
    bool is_others = false;
    std::span<stmt *> body;
};

struct stmt {
    stmt_kind kind = stmt_kind::assign;
    int line = 0; // of the assignment target, for "undeclared" diagnostics
    int column = 0;
    std::string_view target;  // assign: the target signal or variable name
    bool is_variable = false; // assign: target was written with ':=', not '<='
    expr *index = nullptr;    // assign: non-null for an array element target, 'target(index)'
    std::string_view field;   // assign: non-empty for a record field target, 'target.field'
    expr *value = nullptr;    // assign: the right-hand side; wait_until/assert_stmt: the condition;
                              // return_stmt: the returned value
    std::span<if_branch> branches; // if_stmt: 'if', each 'elsif' and a trailing 'else'
    expr *selector = nullptr;      // case_stmt: the selector expression
    std::span<case_choice> cases;  // case_stmt: each 'when' alternative
    // assert_stmt only (see stmt_kind::assert_stmt's own comment):
    std::string_view assert_message; // the 'report' string, already unescaped; empty when
                                     // `assert_has_message` is false (VHDL's own default
                                     // message, "Assertion violation.", applies instead)
    bool assert_has_message = false;
    severity_level assert_severity = severity_level::error; // VHDL's own default severity
    // for_loop only: same bound shape as for_generate_decl's own (a
    // literal or a package-constant name with an optional "+ N"/"- N"
    // offset); `body` is the loop's own sequential statements.
    std::string_view loop_var;
    bool loop_ascending = false; // true for "to", false for "downto"
    int loop_first_bound = 0;
    std::string_view loop_first_bound_name;
    int loop_first_bound_line = 0;
    int loop_first_bound_column = 0;
    // Non-empty exactly for a bound shaped '<name>'length [+N|-N]' (see
    // subtype_indication::first_bound_attribute_base); mutually
    // exclusive with loop_first_bound_name.
    std::string_view loop_first_bound_attribute_base;
    int loop_second_bound = 0;
    std::string_view loop_second_bound_name;
    int loop_second_bound_line = 0;
    int loop_second_bound_column = 0;
    std::string_view loop_second_bound_attribute_base; // same shape, for the second bound
    // Non-empty exactly for 'for <var> in <name>'range loop ...;': the
    // other bound fields above are unused, and this instead names the
    // array whose every index to iterate (see lower.cpp's
    // lower_for_loop_stmt) -- most often an unconstrained function
    // parameter, resolved only once lowering knows that call's actual
    // width (see lowerer::lower_function_specialization).
    std::string_view loop_range_attribute_base;
    // Non-null exactly when a bound is a general expression, e.g.
    // '(d'length/4)-1' (see lowerer::fold_bound_expr). Mutually
    // exclusive with every other bound field above, for the same bound.
    expr *loop_first_bound_expr = nullptr;
    expr *loop_second_bound_expr = nullptr;
    std::span<stmt *> body;
};

struct concurrent_assign {
    std::string_view target;
    int line = 0;
    int column = 0;
    expr *index = nullptr;  // non-null for an array element target, 'target(index)'
    std::string_view field; // non-empty for a record field target, 'target.field'
    expr *value = nullptr;
};

// A concurrent 'assert <condition> [report <message>] [severity <level>];'
// statement (docs/CHECKLIST.md M4): same fields as stmt's own assert_stmt
// case, since the grammar is identical, just at the concurrent level
// instead of sequential -- lowering wraps one in a synthetic
// 'always_comb' process (see lower.cpp's lower_concurrent_assert), since
// real VHDL already gives a concurrent assertion the same
// "re-evaluate whenever anything it reads changes" meaning a combinational
// process has.
struct concurrent_assert {
    expr *condition = nullptr;
    std::string_view assert_message;
    bool assert_has_message = false;
    severity_level assert_severity = severity_level::error;
    int line = 0;
    int column = 0;
};

struct process_stmt {
    std::span<std::string_view> sensitivity;
    std::span<variable_decl> locals;
    std::span<stmt *> body;
};

// One 'name [, name...] : [in] <type>' parameter of a function's own
// '(<params>)' list -- a function parameter's mode is always 'in' in
// real VHDL (an optional, often-omitted keyword this parser just skips;
// see parse_function_declaration), unlike a port's, so this has no
// `port_mode` field at all, distinct from port_decl.
struct param_decl {
    std::string_view name;
    subtype_indication type;
};

// A 'function <name> (<params>) return <type> is <declarative part>
// begin <sequential statements> end [function] [<name>];' declaration,
// in an architecture's declarative part (docs/CHECKLIST.md M4's
// "subprograms"). Its own declarative part is 'variable' only, same
// restriction a process's own has; its body is the exact same
// sequential-statement grammar a process's own is ('if'/'case'/
// assignment/'assert', plus 'return', this bullet's own addition) --
// lowering renders it as a genuinely separate SV 'function', not
// inlined at each call site, since the two are already a near-exact
// match (down to 'return' itself). Only a function with exactly one
// 'return' value is supported at all: VHDL *procedures* (no return
// value, but possibly several 'out'/'inout' parameters instead) are a
// separate, unsupported construct -- a bare, valueless 'return;'
// statement (only meaningful in one) is a clear, recovering parse-time
// error, not silently accepted. A package-declared function isn't
// supported either (packages only support 'constant' declarations so
// far, the same limitation the "packages, dependency search" bullet
// already documents); only an architecture-local one is.
struct function_decl {
    std::string_view name;
    std::span<param_decl> params;
    subtype_indication return_type;
    std::span<variable_decl> locals;
    std::span<stmt *> body;
    int line = 0;
    int column = 0;
};

// One item of a 'generic map ( ... )' or 'port map ( ... )' association
// list: '<formal> => <actual>' (named; the common, unambiguous form) or
// a bare '<actual>' (positional, `formal_name` empty, mapped by
// declaration order). `actual` is null exactly when the item is 'open'
// (a port explicitly left unconnected; meaningless in a generic map,
// which lowering rejects).
struct association_item {
    std::string_view formal_name;
    expr *actual = nullptr;
    bool is_open = false;
    int line = 0;
    int column = 0;
};

// A direct entity instantiation statement: 'label : entity
// <library>.<entity_name> [generic map ( ... )] [port map ( ... )];' --
// the modern, VHDL-2008-encouraged form, needing no separate
// 'component' declaration first -- or (`is_component` set) the older
// component-instantiation form, 'label : [component] <component_name>
// [generic map ( ... )] [port map ( ... )];', which does: `entity_name`
// then holds that component's own name, checked against a
// `component_decl` in the same architecture, not an entity directly
// (docs/CHECKLIST.md M4; see component_decl below for the binding rule
// lowering actually uses). A direct entity instantiation's own
// `entity_name` is already resolved past its library prefix (e.g.
// 'work.'), which this parser accepts but otherwise ignores -- every
// input file is one flat namespace of entities regardless of library
// (docs/CHECKLIST.md's "dependency search" already treats packages the
// same way); that prefix is mandatory there (checked directly against
// GHDL, which rejects a bare name), unlike a component instantiation's
// name, which is never library-qualified. A direct entity instantiation
// may also name a specific architecture explicitly, 'entity
// <library>.<entity_name>(<architecture_name>)' -- `architecture_name`
// holds that name, empty when not given (docs/CHECKLIST.md M4; never
// set for a component instantiation, which has no such syntax of its
// own -- VHDL selects a component's architecture, if ever, through a
// separate 'configuration', still unsupported).
struct instance_decl {
    std::string_view label;
    std::string_view entity_name;
    std::string_view architecture_name;
    bool is_component = false;
    std::span<association_item> generic_map;
    std::span<association_item> port_map;
    int line = 0;
    int column = 0;
};

// A 'component <name> ... end component [<name>];' declaration, in an
// architecture's or a package's declarative part. Only default binding
// is supported: binds to the entity of the same name anywhere in the design.
struct component_decl {
    std::string_view name;
    std::span<generic_decl> generics;
    std::span<port_decl> ports;
    int line = 0;
    int column = 0;
};

// The narrow set of concurrent statements a generate body (for or if)
// may contain in this first slice (docs/CHECKLIST.md M4): concurrent
// signal assignments and instance statements only -- no process, no
// local declaration of any kind, and no further nested block or
// generate statement (each a clear, recovering parse-time error
// instead of silently dropped). An architecture's or a block's own
// body has no such restriction; see parser.cpp's parse_generate_body.
struct generate_body {
    std::span<concurrent_assign> assigns;
    std::span<instance_decl> instances;
};

// A 'label : for <var> in <bound> to|downto <bound> generate ...  end
// generate [<label>];' statement (docs/CHECKLIST.md M4). `<bound>` is
// the same literal-or-named-constant/generic shape every other range in
// this parser already resolves (see parse_range_bound); lowering fully
// unrolls the loop once that resolves to concrete values, rather than
// emitting SV's own 'generate for' -- there is nothing left to keep
// symbolic once the bound is already known at conversion time, which it
// always has to be here too.
struct for_generate_decl {
    std::string_view label;
    std::string_view var_name;
    bool ascending = false; // true for "to", false for "downto"
    int first_bound = 0;
    std::string_view first_bound_name;
    int first_bound_line = 0;
    int first_bound_column = 0;
    int second_bound = 0;
    std::string_view second_bound_name;
    int second_bound_line = 0;
    int second_bound_column = 0;
    generate_body body;
    int line = 0;
    int column = 0;
};

// One 'if'/'elsif' (`condition` set) or the final, optional 'else'
// (`condition` null) arm of an if-generate statement.
struct if_generate_branch {
    expr *condition = nullptr;
    generate_body body;
};

// A 'label : if <condition> generate ... [elsif <condition> generate
// ...] [else generate ...] end generate [<label>];' statement
// (docs/CHECKLIST.md M4). Lowering selects exactly one branch (the
// first whose condition folds true, or the final 'else' if every
// condition folds false, or none at all if there is no 'else' either --
// matching real VHDL exactly) at conversion time, from the generic's
// own default value where one is involved: there is no way to keep an
// *entire alternative circuit* symbolic in the output the way a plain
// generic-dependent width can be, so unlike that case, this one really
// does specialize, not keep (docs/PLAN.md's `generic-width` option,
// reused here by analogy though this isn't a width).
struct if_generate_decl {
    std::string_view label;
    std::span<if_generate_branch> branches;
    int line = 0;
    int column = 0;
};

// A plain (unguarded) block statement: 'label : block [is] <declarative
// part> begin <concurrent statements> end block [<label>];'. A guarded
// block ('block (<expr>)') is not supported (docs/CHECKLIST.md
// Backlog's "guarded blocks"): a plain one has no behavior of its own
// beyond scoping, so lowering simply inlines its contents into the
// architecture (or, one level deep, the block) that contains it -- see
// lower.cpp. Unlike an architecture body, a block's own concurrent part
// may not itself contain a further nested block or generate statement
// yet (a clear, recovering parse-time error instead of silently
// dropped); its declarative part is signals and types only, same as an
// architecture's, with no 'component' declarations of its own.
struct block_decl {
    std::string_view label;
    std::span<type_decl> types;
    std::span<signal_decl> signals;
    std::span<concurrent_assign> assigns;
    std::span<process_stmt> processes;
    std::span<instance_decl> instances;
    std::span<concurrent_assert> asserts;
    int line = 0;
    int column = 0;
};

struct architecture_decl {
    std::string_view name;
    int line = 0; // of the architecture name, for multi-arch diagnostics
    int column = 0;
    std::string_view entity_name; // resolved against entity_decl::name later
    std::span<type_decl> types;
    std::span<component_decl> components;
    std::span<signal_decl> signals;
    std::span<shared_variable_decl> shared_variables;
    std::span<function_decl> functions;
    std::span<concurrent_assign> assigns;
    std::span<process_stmt> processes;
    std::span<instance_decl> instances;
    std::span<block_decl> blocks;
    std::span<for_generate_decl> for_generates;
    std::span<if_generate_decl> if_generates;
    std::span<concurrent_assert> asserts;
    std::span<use_ref> used_packages; // this architecture's own 'use' context clause
};

struct design_file {
    std::span<entity_decl *> entities;
    std::span<architecture_decl *> architectures;
    std::span<package_decl *> packages;
    std::span<package_body *> package_bodies;
};

} // namespace hb::vhdl
