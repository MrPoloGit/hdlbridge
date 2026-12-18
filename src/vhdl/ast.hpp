// ast.hpp - VHDL syntax tree: entities, architectures, ports, signals, process variables,
// statements and the expressions M2 needs, plus an entity's integer 'generic' clause (M4). Other
// declarations arrive in later milestones (docs/CHECKLIST.md). SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "common/node_list.hpp"

namespace hb::vhdl
{

struct expr; // constant_decl holds a pointer to one; see expr's own definition below

enum class port_mode : std::uint8_t {
    IN_MODE,
    OUT_MODE,
    INOUT_MODE,
    BUFFER_MODE,
    LINKAGE_MODE,
};

// A type mark plus its constraint, if any. `constraint_text` is the raw source text, for
// diagnostics/fallback. `has_constant_range` is set for a simple "(<bound> downto|to <bound>)"
// shape; a <bound> is a decimal literal or constant with an optional "+ N"/"- N".
struct expr;

struct subtype_indication {
    std::string_view name;
    int line = 0; // of the type-mark name, for type-error diagnostics
    int column = 0;
    std::string_view constraint_text;
    bool has_constant_range = false;
    bool ascending = false; // true for "to", false for "downto"
    // The two bounds in source order: "N downto M" makes first_bound=N the high index, "N to
    // M" the low one. Width is |first - second| + 1. A non-empty `*_bound_name` means that
    // bound is a package constant's value plus the offset, resolved by lowering.
    int first_bound = 0;
    int second_bound = 0;
    std::string_view first_bound_name;
    int first_bound_line = 0;
    int first_bound_column = 0;
    std::string_view second_bound_name;
    int second_bound_line = 0;
    int second_bound_column = 0;
    // Non-empty exactly for '<base>'length [+N|-N]' as `first_bound` (e.g. 'd'length-1 downto 0'):
    // resolved only once lowering knows '<base>''s width (lower.cpp's
    // lower_function_specialization). Mutually exclusive with `first_bound_name`.
    std::string_view first_bound_attribute_base;
    // Set for a scalar type's unparenthesized 'range <low> to|downto <high>' (e.g. 'natural range 0
    // to 2'). Never used for `has_constant_range`'s bound fields; the range is never enforced, like
    // integer/natural/positive with no constraint.
    bool has_scalar_range = false;
    // Non-empty for a 'string' subtype's low bound shaped '<name>'length [+|-|*|/ N]'
    // (lower_subtype uses it to pre-size the SV string). `has_constant_range` stays false for this
    // shape.
    std::string_view string_length_base;
    char string_length_op = '\0';  // '+', '-', '*', '/', or '\0' for '<name>'length' alone
    int string_length_operand = 0; // meaningless when `string_length_op` is '\0'
    // Set with `has_constant_range`: the two bounds as written, for any that isn't simple.
    expr *first_expr = nullptr;
    expr *second_expr = nullptr;
};

// A 'constant' declaration, in a package declaration or body (local ones are not yet supported).
// `value` is null for a deferred constant (declared in a package declaration, defined in its body).
// Only plain integer types are supported so far, so `type` is parsed but not otherwise checked.
struct constant_decl {
    std::string_view name;
    subtype_indication type;
    expr *value = nullptr;
    int line = 0;
    int column = 0;
};

// One 'name : type [:= default]' entry of an entity's 'generic ( ... );' clause. Only
// integer-family types lower; anything else is a clear error. A null `default_value` is
// also rejected, since no instantiation is checked to supply one itself.
struct generic_decl {
    std::string_view name;
    subtype_indication type;
    expr *default_value = nullptr;
    int line = 0;
    int column = 0;
};

// One `use <library>.<rest...>;` context-clause item, on the entity/architecture it applies
// to. `ieee`/`std` uses are the built-in std_logic_1164/numeric_std support and aren't
// recorded, so every `use_ref` names a user package this design depends on.
struct use_ref {
    std::string_view package_name;
    int line = 0;
    int column = 0;
};

struct port_decl {
    std::string_view name;
    port_mode mode = port_mode::IN_MODE;
    subtype_indication type;
    expr *default_value = nullptr; // the ':= <value>', if written
};

struct signal_decl {
    std::string_view name;
    subtype_indication type;
    // The source's ':=' default, if any, parsed by parse_initial_value. Only an array's can
    // be emitted; lowering rejects any other unless '--opt init-value=drop' is given.
    expr *default_value = nullptr;
};

// A 'shared variable <name> [, <name>...] : <type> [:= <default>];' declaration. Same shape
// as signal_decl, but lowering marks it to skip read-after-write shadowing: every process
// sees it immediately, the common inferred-RAM idiom.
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

// One field of a record type declaration: '<name> : <type>;'.
struct record_field_decl {
    std::string_view name;
    subtype_indication type;
    int line = 0;
    int column = 0;
};

// A 'type <name> is ...;' declaration: an enumeration ('is (<literal>, ...)') or an array
// ('is array (<bound> to|downto <bound>) of <element>'), with bounds shaped like
// subtype_indication's (resolved by lowering's resolve_bound).
struct type_decl {
    std::string_view name;
    int line = 0;
    int column = 0;
    bool is_array = false;
    bool is_record = false;

    // Enumeration form only:
    std::span<enum_literal> literals;

    // Array form only: '(<first> to|downto <second>)', or '(<index_type>)', or
    // '(natural range <>)' (`unconstrained`).
    bool ascending = false; // true for "to", false for "downto"
    expr *first_bound = nullptr;
    expr *second_bound = nullptr;
    std::string_view index_type_name;
    bool unconstrained = false;
    subtype_indication element_type;

    // Record form only, in declaration order:
    std::span<record_field_decl> fields;
};

// A process-local 'variable'. Unlike a signal, its new value is visible to the next statement that
// reads it (VHDL 9.3.1), so lowering always emits blocking assignment ('=', never '<='). Scoped to
// the declaring process.
struct variable_decl {
    std::string_view name;
    subtype_indication type;
    expr *default_value = nullptr; // ':= <value>', if written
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

// A package declaration: 'package <name> is ... end [package] [<name>];'. Supports 'constant',
// 'type' and 'component' declarations, and function prototypes (bodies live in the package body);
// procedures are a later, separate bullet.
struct package_decl {
    std::string_view name;
    int line = 0; // of the package name, for "declared more than once" diagnostics
    int column = 0;
    std::span<constant_decl> constants;
    std::span<type_decl> types;
    hb::common::node_list<function_decl> functions; // prototypes only (no body)
    hb::common::node_list<component_decl> components;
};

// 'package body <name> is ... end [package body] [<name>];', matched to its package_decl by name
// (case-insensitive) at lowering. Its constants supply values for the decl's deferred constants;
// its functions supply the prototypes' bodies.
struct package_body {
    std::string_view name;
    std::span<constant_decl> constants;
    hb::common::node_list<function_decl> functions;
};

// Expressions: names, '0'/'1' and decimal literals, (others => ..) fills, concatenation,
// relational/logical operators, and a short allow-list of functions/attributes
// (rising_edge, 'event). Everything else errors during IR lowering.
enum class expr_kind : std::uint8_t {
    NAME,
    BIT_LITERAL,
    INT_LITERAL,
    VECTOR_LITERAL, // a quoted literal like "0101", for a std_logic_vector/bit_vector value
    OTHERS_FILL,
    UNARY,
    BINARY,
    CALL,
    ATTRIBUTE,
    COND,  // 'b when a else c', a concurrent conditional signal assignment's waveform chain;
           // see parser.cpp's parse_conditional_waveform_rest. 'c' is the next 'when'/'else' link,
           // or the chain's final (when-less) default value.
    FIELD, // 'a.text': a record field read, 'a' the record-valued prefix
    INDEXED,          // '<prefix>(i)' where the prefix is not a bare name (that is 'call');
                      // 'a' is the prefix, 'args' holds the index
    ARRAY_AGGREGATE,  // '(v0, v1, ..., vn)', a positional list of two or more element values
                      // (never 'others'), parsed only at parse_initial_value's call site, not
                      // the general expression grammar. 'args' holds the elements in order.
    OTHERS_CHOICE,    // the 'others' in an array aggregate's `choices`
    RECORD_AGGREGATE, // '(f1 => v1, f2 => v2, ...)', a record-typed constant's own value
                      // (docs/CHECKLIST.md M4's "NEORV32 whole core"). 'field_names[i]' names
                      // 'args[i]''s own field, in source order; see parse_initial_value.
    SLICE_READ,       // '<base>(<hi> downto|to <lo>)' read as a value, distinct from the
                      // same shape as an assignment target (stmt::index) or a single dynamic
                      // index/call (also 'call'-shaped). 'a' is the prefix, 'b'/'c' the
                      // two bounds (see `slice_ascending`).
};

enum class unary_op : std::uint8_t {
    LOGICAL_NOT,
    NEGATE, // unary '-'; see parse_additive_expression
};

enum class binary_op : std::uint8_t {
    ADD,
    SUB,
    MUL,
    DIV,
    MOD,
    REM,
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
    // '**' (exponentiation): lowered only when both sides fold to a compile-time constant (literal,
    // generic or loop variable); there is no synthesizable SV operator for a runtime power, so
    // anything else is a clear error (see lower.cpp's lower_expr).
    POW,
};

struct expr {
    expr_kind kind = expr_kind::NAME;
    int line = 0; // for "undeclared name"/"unknown function" diagnostics
    int column = 0;
    std::string_view text; // name: the identifier; bit_literal/vector_literal: the raw spelling
    unary_op uop = unary_op::LOGICAL_NOT;
    binary_op bop = binary_op::ADD;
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
    // array_aggregate only: empty if all positional, else parallel to 'args' (null: positional).
    std::span<expr *> choices;
};

struct stmt; // if_branch/case_choice hold pointers to stmt, so a full definition isn't needed yet

enum class stmt_kind : std::uint8_t {
    ASSIGN,
    IF_STMT,
    CASE_STMT,
    WAIT_UNTIL,  // 'wait until <condition>;'; see parse_wait_statement
    ASSERT_STMT, // 'assert <condition> [report <message>] [severity <level>];'. Only a
                 // plain, literal 'report' string is supported, to avoid colliding with how
                 // a bare quoted literal (vector_literal) is read elsewhere in this grammar.
    RETURN_STMT, // 'return <expr>;', a function body's only way to produce its result
                 // (docs/CHECKLIST.md M4's "subprograms"); see parse_return_statement. A bare
                 // 'return;' with no value, only meaningful in a procedure, isn't supported --
                 // procedures aren't either (see function_decl's own doc comment).
    FOR_LOOP,    // 'for <var> in <bound> to|downto <bound> loop ... end loop;', a *sequential*
                 // loop; always fully unrolled, like for_generate_decl. 'exit'/'next' aren't
                 // supported: the body reuses the ordinary statement dispatcher, which can't
                 // parse either, so each is a clear error rather than silently wrong unrolling.
    EXIT_LOOP,   // 'exit [when <condition>];', the condition in 'value'
    NEXT_LOOP,   // 'next [when <condition>];', likewise
};

// VHDL's four predefined 'severity_level' literals (from 'std.standard', always visible), used by
// 'assert'/'report' (docs/CHECKLIST.md M4). Matched case-insensitively as plain identifiers, not as
// a general expression, since a literal severity is how real code always writes it.
enum class severity_level : std::uint8_t {
    NOTE,
    WARNING,
    ERROR,
    FAILURE,
};

struct if_branch {
    expr *condition = nullptr; // nullptr only for the trailing 'else'
    std::span<stmt *> body;
    int line = 0;
};

// One 'when' alternative of a case statement. `values` is empty exactly
// when `is_others` is set.
struct case_choice {
    std::span<expr *> values;
    bool is_others = false;
    std::span<stmt *> body;
    int line = 0;
};

struct stmt {
    stmt_kind kind = stmt_kind::ASSIGN;
    int line = 0; // of the assignment target, for "undeclared" diagnostics
    int column = 0;
    std::string_view target;     // assign: the target signal or variable name
    bool is_variable = false;    // assign: target was written with ':=', not '<='
    expr *index = nullptr;       // assign: non-null for an array element target, 'target(index)'
    std::string_view field;      // assign: non-empty for a record field target, 'target.field'
    expr *target_expr = nullptr; // assign: the whole target, when it is deeper than the above
    expr *value = nullptr; // assign: the right-hand side; wait_until/assert_stmt: the condition;
                           // return_stmt: the returned value
    std::span<if_branch> branches; // if_stmt: 'if', each 'elsif' and a trailing 'else'
    expr *selector = nullptr;      // case_stmt: the selector expression
    std::span<case_choice> cases;  // case_stmt: each 'when' alternative
    // assert_stmt only (see stmt_kind::assert_stmt's own comment):
    std::string_view assert_message; // the 'report' string, already unescaped; empty when
                                     // `assert_has_message` is false (VHDL's own default
                                     // message, "Assertion violation.", applies instead)
    bool assert_has_message = false;
    expr *assert_report = nullptr; // the 'report' expression, when it isn't one plain literal
    severity_level assert_severity = severity_level::ERROR; // VHDL's own default severity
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
    // Non-empty exactly for 'for <var> in <name>'range loop ...;': names the array to
    // iterate every index of, usually an unconstrained function parameter, resolved once
    // lowering knows that call's width (lowerer::lower_function_specialization).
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
    expr *index = nullptr;       // non-null for an array element target, 'target(index)'
    std::string_view field;      // non-empty for a record field target, 'target.field'
    expr *target_expr = nullptr; // the whole target, when it is deeper than the above
    expr *value = nullptr;
};

// A concurrent 'assert <condition> [report <message>] [severity <level>];'. Same fields as
// stmt's assert_stmt, since the grammar is identical. Lowering wraps it in a synthetic
// 'always_comb' process: a concurrent assertion already re-evaluates on any change.
struct concurrent_assert {
    expr *condition = nullptr;
    std::string_view assert_message;
    bool assert_has_message = false;
    expr *assert_report = nullptr;
    severity_level assert_severity = severity_level::ERROR;
    int line = 0;
    int column = 0;
};

struct process_stmt {
    int line = 0; // of 'process', for diagnostics
    int column = 0;
    std::span<std::string_view> sensitivity;
    std::span<variable_decl> locals;
    std::span<stmt *> body;
};

// One 'name [, name...] : [in] <type>' parameter of a function's '(<params>)' list. Mode is always
// 'in' in VHDL functions (the optional keyword is skipped by parse_function_declaration), so there
// is no `port_mode` field, unlike port_decl.
struct param_decl {
    std::string_view name;
    subtype_indication type;
};

// A 'function <name> (<params>) return <type> is ... end [function] [<name>];', in an
// architecture or a package. Body uses the process grammar plus 'return', lowering to a
// separate SV 'function'. Procedures aren't supported.
struct function_decl {
    std::string_view name;
    std::span<param_decl> params;
    subtype_indication return_type;
    std::span<variable_decl> locals;
    std::span<stmt *> body;
    int line = 0;
    int column = 0;
};

// One item of a 'generic map ( ... )' or 'port map ( ... )' list: named '<formal> =>
// <actual>' or bare positional '<actual>'. `actual` is null exactly for an 'open' port
// (meaningless in a generic map, which lowering rejects).
struct association_item {
    std::string_view formal_name;
    expr *actual = nullptr;
    bool is_open = false;
    int line = 0;
    int column = 0;
};

// A direct entity instantiation ('label : entity <lib>.<name> [generic map] [port map];'),
// or with `is_component` set, a component instantiation checked against its component_decl.
// The library prefix is required but ignored (all inputs form one flat entity namespace).
struct instance_decl {
    std::string_view label;
    std::string_view entity_name;
    std::string_view architecture_name; // an explicit '(<arch>)', empty if none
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

struct for_generate_decl;
struct if_generate_decl;
struct block_decl;

// A declarative part plus concurrent statements: a block's or generate's body, and (with more
// declaration kinds) an architecture's.
struct concurrent_region {
    std::span<constant_decl> constants;
    std::span<type_decl> types;
    std::span<signal_decl> signals;
    std::span<concurrent_assign> assigns;
    std::span<process_stmt> processes;
    std::span<instance_decl> instances;
    std::span<concurrent_assert> asserts;
    hb::common::node_list<block_decl> blocks;
    hb::common::node_list<for_generate_decl> for_generates;
    hb::common::node_list<if_generate_decl> if_generates;
};

// A 'label : for <var> in <bound> to|downto <bound> generate ... end generate [<label>];'.
struct for_generate_decl {
    std::string_view label;
    std::string_view var_name;
    bool ascending = false; // true for "to", false for "downto"
    expr *first_bound = nullptr;
    expr *second_bound = nullptr;
    concurrent_region body;
    int line = 0;
    int column = 0;
};

// One 'if'/'elsif' (`condition` set) or the final, optional 'else'
// (`condition` null) arm of an if-generate statement.
struct if_generate_branch {
    expr *condition = nullptr;
    concurrent_region body;
};

// A 'label : if <cond> generate ... [elsif ...] [else ...] end generate [<label>];'.
struct if_generate_decl {
    std::string_view label;
    std::span<if_generate_branch> branches;
    int line = 0;
    int column = 0;
};

// A plain (unguarded) block: 'label : block [is] <decls> begin <statements> end block
// [<label>];'. Guarded blocks are unsupported. A plain block only scopes, so lowering
// inlines it into its enclosing region.
struct block_decl : concurrent_region {
    std::string_view label;
    int line = 0;
    int column = 0;
};

struct architecture_decl : concurrent_region {
    std::string_view name;
    int line = 0; // of the architecture name, for multi-arch diagnostics
    int column = 0;
    std::string_view entity_name; // resolved against entity_decl::name later
    std::span<component_decl> components;
    std::span<shared_variable_decl> shared_variables;
    std::span<function_decl> functions;
    std::span<use_ref> used_packages; // this architecture's own 'use' context clause
};

struct design_file {
    std::span<entity_decl *> entities;
    std::span<architecture_decl *> architectures;
    std::span<package_decl *> packages;
    std::span<package_body *> package_bodies;
};

} // namespace hb::vhdl
