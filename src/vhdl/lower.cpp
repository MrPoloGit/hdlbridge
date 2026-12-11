// lower.cpp - lowers one entity+architecture pair into an IR module.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/lower.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::vhdl
{

namespace
{

std::string to_lower(std::string_view s)
{
    std::string r(s);
    for (char &c : r) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}

// Every vector-family type name this project lowers (std_logic_vector/
// std_ulogic_vector/bit_vector/unsigned/signed) -- used to recognize a
// genuinely unconstrained one (no range at all), real VHDL's own
// polymorphic-width subprogram parameter (docs/CHECKLIST.md M4's
// "NEORV32 whole core"; see lowerer::lower_function_specialization).
bool is_vector_family_type_name(std::string_view lname)
{
    return lname == "std_logic_vector" || lname == "std_ulogic_vector" || lname == "bit_vector" ||
           lname == "unsigned" || lname == "signed";
}

// VHDL std_logic/std_ulogic has nine values; SV only has four (0, 1, x,
// z). This is the default "map" mapping (docs/PLAN.md section 5,
// `nine-value` option): weak values collapse to their strength-implied
// logic value, and everything else unknown becomes 'x'. An empty result
// means `c` isn't a std_logic value at all.
std::string_view map_bit_literal(char c)
{
    switch (c) {
    case '0':
        return "0";
    case '1':
        return "1";
    case 'Z':
        return "z";
    case 'X':
    case 'U':
    case 'W':
    case '-':
        return "x";
    case 'L':
        return "0";
    case 'H':
        return "1";
    default:
        return {};
    }
}

// A decimal literal's text with underscores stripped, parsed as an int;
// used for 'resize''s constant width argument. Mirrors
// parser.cpp's parse_decimal_literal_value, which isn't visible here.
int parse_int_literal(std::string_view spelling)
{
    std::string digits;
    digits.reserve(spelling.size());
    for (char c : spelling) {
        if (c != '_') {
            digits.push_back(c);
        }
    }
    int value = 0;
    // NOLINTNEXTLINE(*-pointer-arithmetic)
    std::from_chars(digits.data(), digits.data() + digits.size(), value);
    return value;
}

std::optional<double> fold_const_real_expr(const expr &e, const constant_table &known);

// Optional context for folding a '<name>'length/'high/'low' attribute:
// non-null `names` only while lowering is inside one specialization's
// own body (see lowerer::unconstrained_param_width_).
struct unconstrained_width_context {
    const std::vector<std::string> *names = nullptr;
    int width = 0;
};

// Folds a package constant's value expression against the constants
// already known (earlier constants in the same package, in declaration
// order). A literal, a name lookup, unary negate, +, -, *, / and (for an
// if-generate condition, docs/CHECKLIST.md M4: see
// lowerer::lower_if_generate, the only caller that ever produces one of
// these) a comparison are all supported directly -- enough for the
// derived-width constants real packages use (e.g. "ADDR_WIDTH : integer
// := DATA_WIDTH / 8") and a generic-dependent if-generate condition
// (e.g. "if WIDTH > 8 generate"). A single further case, 'integer(..)',
// is the one bridge back from `fold_const_real_expr`'s own, separate
// `ieee.math_real` folding (docs/CHECKLIST.md M4): real code's most
// common use of that package is exactly the
// "integer(ceil(log2(real(DEPTH))))" idiom for a memory's address
// width, which needs a real-valued intermediate this function's own
// `long long` can't represent, but always ends back in one real VHDL
// itself also requires an explicit 'integer(..)' conversion for, which
// is why that's the only math_real-shaped case handled here directly
// rather than in the real-valued function itself. This still isn't
// general constant folding: no other functions, no non-integer types,
// and no 'and'/'or'/'not' are supported.
std::optional<long long> fold_const_expr(const expr &e, const constant_table &known,
                                         const unconstrained_width_context &unconstrained = {})
{
    switch (e.kind) {
    case expr_kind::int_literal:
        return static_cast<long long>(parse_int_literal(e.text));
    case expr_kind::name: {
        std::string lname = to_lower(e.text);
        if (lname == "true" || lname == "false") {
            return lname == "true" ? 1 : 0;
        }
        auto it = known.find(lname);
        return it != known.end() ? std::optional<long long>(it->second) : std::nullopt;
    }
    case expr_kind::attribute: {
        if (!unconstrained.names) {
            return std::nullopt;
        }
        const std::vector<std::string> &names = *unconstrained.names;
        if (std::find(names.begin(), names.end(), to_lower(e.text)) == names.end()) {
            return std::nullopt;
        }
        std::string attr = to_lower(e.callee);
        if (attr == "length") {
            return static_cast<long long>(unconstrained.width);
        }
        if (attr == "high") {
            return static_cast<long long>(unconstrained.width - 1);
        }
        if (attr == "low") {
            return 0;
        }
        return std::nullopt;
    }
    case expr_kind::unary: {
        if (e.uop != unary_op::negate) {
            return std::nullopt;
        }
        std::optional<long long> v = fold_const_expr(*e.a, known, unconstrained);
        return v ? std::optional<long long>(-*v) : std::nullopt;
    }
    case expr_kind::binary: {
        std::optional<long long> a = fold_const_expr(*e.a, known, unconstrained);
        std::optional<long long> b = fold_const_expr(*e.b, known, unconstrained);
        if (!a || !b) {
            return std::nullopt;
        }
        switch (e.bop) {
        case binary_op::add:
            return *a + *b;
        case binary_op::sub:
            return *a - *b;
        case binary_op::mul:
            return *a * *b;
        case binary_op::div:
            return *b != 0 ? std::optional<long long>(*a / *b) : std::nullopt;
        case binary_op::eq:
            return *a == *b ? 1 : 0;
        case binary_op::neq:
            return *a != *b ? 1 : 0;
        case binary_op::lt:
            return *a < *b ? 1 : 0;
        case binary_op::lte:
            return *a <= *b ? 1 : 0;
        case binary_op::gt:
            return *a > *b ? 1 : 0;
        case binary_op::gte:
            return *a >= *b ? 1 : 0;
        case binary_op::pow: {
            // VHDL itself requires a non-negative exponent for an
            // integer base (LRM 9.2.5: a negative one only ever makes
            // sense for a real-typed base, which this folder doesn't
            // handle at all).
            if (*b < 0) {
                return std::nullopt;
            }
            long long result = 1;
            for (long long i = 0; i < *b; ++i) {
                result *= *a;
            }
            return result;
        }
        default:
            return std::nullopt;
        }
    }
    case expr_kind::call: {
        if (to_lower(e.callee) == "integer" && e.args.size() == 1) {
            std::optional<double> v = fold_const_real_expr(*e.args[0], known);
            if (!v) {
                return std::nullopt;
            }
            // VHDL's real-to-integer conversion rounds to the nearest
            // integer, with a tie rounding away from zero (LRM 9.2.4) --
            // exactly std::llround's own documented rule.
            return static_cast<long long>(std::llround(*v));
        }
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

// The 'ieee.math_real' side of constant folding (docs/CHECKLIST.md M4):
// a narrow, separate real-valued mirror of `fold_const_expr` above, for
// exactly the functions that package's own most common RTL idiom needs
// -- computing a memory's address width from its depth, e.g.
// "integer(ceil(log2(real(DEPTH))))". 'real(..)' is the one bridge *into*
// this from the integer world (the reverse of `fold_const_expr`'s own
// 'integer(..)' case); 'ceil', 'floor', 'sqrt' and 'log2' are its single-
// argument functions, and +, -, *, / between two already-real
// subexpressions are supported too, for the rarer case of real
// arithmetic before a final 'ceil'/'floor'. Nothing here ever reaches
// emitted SV text directly: every value folded through this always ends
// at an 'integer(..)' conversion back in `fold_const_expr`, which is the
// only thing a width or a generic default can actually use.
std::optional<double> fold_const_real_expr(const expr &e, const constant_table &known)
{
    switch (e.kind) {
    case expr_kind::unary: {
        if (e.uop != unary_op::negate) {
            return std::nullopt;
        }
        std::optional<double> v = fold_const_real_expr(*e.a, known);
        return v ? std::optional<double>(-*v) : std::nullopt;
    }
    case expr_kind::binary: {
        std::optional<double> a = fold_const_real_expr(*e.a, known);
        std::optional<double> b = fold_const_real_expr(*e.b, known);
        if (!a || !b) {
            return std::nullopt;
        }
        switch (e.bop) {
        case binary_op::add:
            return *a + *b;
        case binary_op::sub:
            return *a - *b;
        case binary_op::mul:
            return *a * *b;
        case binary_op::div:
            return *b != 0.0 ? std::optional<double>(*a / *b) : std::nullopt;
        default:
            return std::nullopt;
        }
    }
    case expr_kind::call: {
        if (e.args.size() != 1) {
            return std::nullopt;
        }
        std::string lcallee = to_lower(e.callee);
        if (lcallee == "real") {
            std::optional<long long> v = fold_const_expr(*e.args[0], known);
            return v ? std::optional<double>(static_cast<double>(*v)) : std::nullopt;
        }
        std::optional<double> v = fold_const_real_expr(*e.args[0], known);
        if (!v) {
            return std::nullopt;
        }
        if (lcallee == "ceil") {
            return std::ceil(*v);
        }
        if (lcallee == "floor") {
            return std::floor(*v);
        }
        if (lcallee == "sqrt") {
            return *v >= 0.0 ? std::optional<double>(std::sqrt(*v)) : std::nullopt;
        }
        if (lcallee == "log2") {
            return *v > 0.0 ? std::optional<double>(std::log2(*v)) : std::nullopt;
        }
        return std::nullopt;
    }
    default:
        return std::nullopt;
    }
}

ir::binary_op map_binary_op(binary_op op)
{
    switch (op) {
    case binary_op::add:
        return ir::binary_op::add;
    case binary_op::sub:
        return ir::binary_op::sub;
    case binary_op::mul:
        return ir::binary_op::mul;
    case binary_op::div:
        return ir::binary_op::div;
    case binary_op::rem:
        return ir::binary_op::rem;
    case binary_op::mod:
        break; // handled specially in lower_expr; see lowerer::lower_mod
    case binary_op::pow:
        break; // handled specially in lower_expr; see lowerer::lower_pow
    case binary_op::concat:
        return ir::binary_op::concat;
    case binary_op::eq:
        return ir::binary_op::eq;
    case binary_op::neq:
        return ir::binary_op::neq;
    case binary_op::lt:
        return ir::binary_op::lt;
    case binary_op::lte:
        return ir::binary_op::lte;
    case binary_op::gt:
        return ir::binary_op::gt;
    case binary_op::gte:
        return ir::binary_op::gte;
    case binary_op::logical_and:
        return ir::binary_op::logical_and;
    case binary_op::logical_or:
        return ir::binary_op::logical_or;
    case binary_op::logical_xor:
        return ir::binary_op::logical_xor;
    case binary_op::logical_nand:
        return ir::binary_op::logical_nand;
    case binary_op::logical_nor:
        return ir::binary_op::logical_nor;
    case binary_op::logical_xnor:
        return ir::binary_op::logical_xnor;
    }
    return ir::binary_op::add; // unreachable
}

ir::severity_level map_severity_level(severity_level s)
{
    switch (s) {
    case severity_level::note:
        return ir::severity_level::note;
    case severity_level::warning:
        return ir::severity_level::warning;
    case severity_level::error:
        return ir::severity_level::error;
    case severity_level::failure:
        return ir::severity_level::failure;
    }
    return ir::severity_level::error; // unreachable
}

// Does the work; `lower()` below just constructs one and runs it. Kept
// out of the header since nothing outside this file needs it.
class lowerer
{
  public:
    lowerer(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
            std::string file_name, const constant_table &constants, const entity_registry &entities,
            lower_options options, std::span<const type_decl> visible_types,
            std::span<const function_decl> visible_functions,
            const record_constant_table &visible_record_constants,
            std::span<const component_decl> visible_components)
        : arena_(arena), diagnostics_(diagnostics), file_name_(std::move(file_name)),
          constants_(constants), entities_(entities), options_(options),
          visible_types_(visible_types), visible_functions_(visible_functions),
          record_constants_(visible_record_constants), visible_components_(visible_components)
    {
    }

    ir::module *run(const entity_decl &entity, const architecture_decl &architecture);

  private:
    void report(int line, int column, std::string message);
    const ir::type *lookup(std::string_view name) const;
    void declare(std::string_view name, ir::type t);
    bool declare_unique(std::string_view name, int line, int column, std::string_view what);
    std::string_view arena_string(const std::string &s);

    std::optional<ir::type> lower_subtype(const subtype_indication &t);
    std::optional<int> resolve_bound(std::string_view name, int offset, int line, int column);
    std::optional<int> resolve_generate_bound(std::string_view name, int offset, int line,
                                              int column);
    std::optional<int> resolve_for_loop_bound(std::string_view name,
                                              std::string_view attribute_base, int offset, int line,
                                              int column);
    std::optional<int> fold_bound_expr(const expr &e);
    std::optional<int> resolve_string_length(const subtype_indication &t);
    std::optional<ir::type> resolve_vector_width(const subtype_indication &t);
    bool is_unconstrained_param_name(std::string_view lname) const;
    void lower_type_decl(const type_decl &t);
    void lower_array_type_decl(const type_decl &t);
    void lower_record_type_decl(const type_decl &t);
    struct target_selector {
        ir::expr *index = nullptr;
        std::string_view field;
    };
    target_selector lower_target_selector(std::string_view target, const expr *index,
                                          std::string_view field, int line, int column);
    ir::expr *lower_expr(const expr &e);
    ir::expr *lower_pow(const expr &e);
    ir::expr *lower_mod(const expr &e);
    ir::expr *lower_resize(const expr &e);
    ir::expr *lower_record_aggregate(const expr &e);
    ir::expr *lower_abs(const expr &e);
    ir::expr *lower_rotate(const expr &e, bool is_left);
    ir::expr *lower_to_integer(const expr &e);
    ir::expr *lower_expr_as(const expr &e, const ir::type &expected);
    ir::expr *lower_string_literal(const expr &e);
    ir::expr *lower_char_literal(const expr &e);
    ir::expr *to_zero_based(ir::expr *one_based_index);
    ir::expr *lower_slice_read(const expr &e);
    struct operand_info {
        int width;
        bool is_signed;
    };
    std::optional<operand_info> resolve_operand_info(const expr &e);
    ir::expr *placeholder();
    ir::stmt *lower_stmt(const stmt &s);
    std::vector<ir::stmt *> lower_stmts(std::span<stmt *> in);
    void lower_for_loop_stmt(const stmt &s, std::vector<ir::stmt *> &out);
    ir::expr *lower_unconstrained_call(const expr &e, const function_decl &f);
    void lower_function_specialization(const function_decl &f,
                                       const std::vector<std::size_t> &param_indices, int width,
                                       const std::string &mangled_name);
    static std::optional<std::pair<std::string_view, ir::clock_edge>>
    recognize_clock_edge(const expr &cond);
    bool lower_process(const process_stmt &p, ir::process &out, int process_index);
    void lower_comb_process(const process_stmt &p, ir::process &out, int process_index);

    void collect_assigned_names(std::span<stmt *> body, std::unordered_set<std::string> &out);
    void collect_read_names(const expr &e, std::unordered_set<std::string> &out);
    void collect_read_names(std::span<stmt *> body, std::unordered_set<std::string> &out);
    // Like collect_assigned_names, but with each assignment's location
    // too, for the "multiple drivers" diagnostic (see driver_sites_).
    void collect_signal_assign_sites(std::span<stmt *> body,
                                     std::vector<std::tuple<std::string_view, int, int>> &out);
    // Records one driver of `target` (see driver_sites_).
    void note_driver_site(std::string_view target, int line, int column);

    std::optional<ir::instance> lower_instance(const instance_decl &inst);
    bool lower_association_list(std::span<association_item> items,
                                const std::vector<std::string_view> &decl_names, bool is_generic,
                                bool require_all, std::string_view entity_name, int line,
                                int column, std::vector<ir::connection> &out);
    void lower_component_decl(const component_decl &c);

    // Lowers one architecture-local 'function' declaration into a
    // genuinely separate ir::function (docs/CHECKLIST.md M4's
    // "subprograms"); registers it into functions_ so later calls to it
    // (never earlier ones -- see this method's own implementation) are
    // recognized by lower_expr's own 'call' case. Returns nullopt,
    // having already reported why, if its name collides with an
    // existing function/component/entity or any part of it fails to
    // lower.
    std::optional<ir::function> lower_function_decl(const function_decl &f);

    // Lowers one already-constant-shaped element of a memory's own
    // initial value (docs/CHECKLIST.md M4's "memory init"): a literal
    // value only -- a general expression (even one that happens to fold,
    // e.g. another constant's name) isn't accepted, since a real
    // elaboration-time memory initializer in practice is always written
    // as a literal. Returns nullptr, having already reported why, for
    // anything else.
    ir::expr *lower_constant_literal(const expr &e, std::string_view signal_name);
    // Lowers an array-typed signal's own ':=' default (either an
    // array_aggregate's positional list or an others_fill) into `out`,
    // one already-lowered literal per element, matching `t.array_depth`
    // exactly. Reports a clear error, leaving `out` empty, for anything
    // else (a plain, un-parenthesized default, a wrong element count, or
    // a non-literal element).
    void lower_array_initial_value(const expr &default_value, const ir::type &t,
                                   std::string_view signal_name, std::vector<ir::expr *> &out);

    // Lowers a concurrent assert statement into a synthetic, always-
    // re-evaluating process containing just the one assertion -- real
    // VHDL already gives a concurrent assertion exactly that
    // "re-evaluate whenever anything it reads changes" meaning a plain
    // combinational process has, so no new IR shape is needed for it.
    ir::process lower_concurrent_assert(const concurrent_assert &a);

    // Lowers one concurrent region's own signal declarations and
    // concurrent statements -- shared between the architecture's own
    // top-level content and each of its (transparent) block statements,
    // see block_decl's own doc comment (a block's own *types*, if any,
    // are lowered separately by the caller, same as the architecture's
    // own already were by the time this is ever called: see run()).
    // Appends to the caller's
    // `assigns_out`/`processes_out`/`instances_out` (never replaces
    // them, since a block's contents join the same flat lists the
    // architecture's own do); `process_index` threads through across
    // every call so read-after-write shadow names stay unique module-
    // wide, not just within one call.
    void lower_block_contents(std::span<signal_decl> signal_decls,
                              std::span<concurrent_assign> raw_assigns,
                              std::span<process_stmt> raw_processes,
                              std::span<instance_decl> raw_instances,
                              std::span<concurrent_assert> raw_asserts,
                              std::vector<ir::concurrent_assign> &assigns_out,
                              std::vector<ir::process> &processes_out,
                              std::vector<ir::instance> &instances_out, int &process_index);

    void lower_for_generate(const for_generate_decl &g,
                            std::vector<ir::concurrent_assign> &assigns_out,
                            std::vector<ir::instance> &instances_out);
    void lower_if_generate(const if_generate_decl &g,
                           std::vector<ir::concurrent_assign> &assigns_out,
                           std::vector<ir::instance> &instances_out);
    void lower_generate_body(const generate_body &body, std::string_view label_prefix,
                             std::vector<ir::concurrent_assign> &assigns_out,
                             std::vector<ir::instance> &instances_out);

    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::string file_name_;
    const constant_table &constants_; // package constants visible here, lowercase key
    const entity_registry &entities_; // every entity in the design, lowercase key
    lower_options options_;
    std::span<const type_decl> visible_types_;           // from a used package, see run()
    std::span<const function_decl> visible_functions_;   // from a used package, see run()
    const record_constant_table &record_constants_;      // package record constants, lowercase key
    std::span<const component_decl> visible_components_; // from a used package, see run()
    std::unordered_map<std::string, ir::type> symbols_;  // in-scope names, lowercase key
    std::unordered_map<std::string, std::string_view>
        spelling_;                                   // lowercase key -> declared spelling
    std::unordered_set<std::string> declared_names_; // every name ever declared, lowercase
    std::unordered_set<std::string> variable_names_; // in-scope variables, lowercase
    std::unordered_map<std::string, std::string_view> raw_shadow_; // active during one comb process
    std::vector<ir::signal> signals_;

    // One declared enumeration type's encoding: `name` is its own
    // original spelling (for lower_subtype's result), `width` its
    // ceil(log2(count)) encoding width, `literal_spellings` its
    // literals' original spellings in declaration (encoding) order.
    struct enum_info {
        std::string_view name;
        int width;
        std::vector<std::string_view> literal_spellings;
    };
    std::unordered_map<std::string, enum_info> enum_types_;           // lowercase type name
    std::unordered_map<std::string, std::string_view> enum_literals_; // lowercase literal name ->
                                                                      // its original spelling

    // One declared array type's shape: `depth` elements, each `element`.
    struct array_info {
        int depth;
        ir::type element;
    };
    std::unordered_map<std::string, array_info> array_types_; // lowercase type name

    // One declared record type's shape: `name` is its own original
    // spelling, `fields` its fields' (lowercase key, original spelling,
    // resolved type) in declaration order.
    struct record_info {
        std::string_view name;
        std::vector<std::tuple<std::string, std::string_view, ir::type>> fields;
    };
    std::unordered_map<std::string, record_info> record_types_; // lowercase type name

    // One of this entity's own declared generics: `name` is its own
    // original spelling (for symbolic emission, see
    // resolve_vector_width), `value` its default's folded value (used
    // for hdlbridge's own internal bookkeeping only -- see
    // ir::type::width_expr).
    struct generic_info {
        std::string_view name;
        long long value;
    };
    std::unordered_map<std::string, generic_info> generics_; // lowercase name

    // One 'component' declared in this architecture (docs/CHECKLIST.md
    // M4): its own declared generic/port names, in declaration order,
    // exactly the shape entity_signature already is -- an instantiation
    // of it is checked against this, never against the entity it binds
    // to by name (see instance_decl's own doc comment).
    std::unordered_map<std::string, entity_signature> components_; // lowercase name

    // One 'function' declared in this architecture (docs/CHECKLIST.md
    // M4's "subprograms"): its own declared spelling (every call site
    // is emitted using this, not the call's own spelling, matching how
    // an instantiated entity's own name is always used over a
    // component's bare instantiation label) and parameter count, enough
    // to check a call against.
    struct function_info {
        std::string_view name;
        std::size_t param_count;
        // Each parameter's lowered type, parallel to param_count -- picks
        // the right literal reading for a call argument (see lower_expr_as).
        std::vector<ir::type> param_types;
    };
    std::unordered_map<std::string, function_info> functions_; // lowercase name

    // A function with a genuinely unconstrained vector parameter (real
    // VHDL's own polymorphic-width subprogram, e.g. NEORV32's
    // 'or_reduce_f(d : std_ulogic_vector)'): never lowered up front like
    // functions_ above, since there is no single SV function signature
    // for it -- see lower_function_specialization. Kept as the raw,
    // unlowered declaration; a call site lowers (or reuses) one
    // concrete-width specialization of it, lazily, from the actual
    // argument's own resolved width.
    std::unordered_map<std::string, const function_decl *> unconstrained_functions_;

    // Every specialization already built so far (mangled name, e.g.
    // 'or_reduce_f_8', lowercase-keyed for dedup) and its own lowered
    // ir::function, in first-built order -- merged into the module's
    // own functions list at the very end of run().
    std::unordered_set<std::string> specialized_names_;
    std::vector<ir::function> specializations_;
    // Marked while its own body is being lowered, so a specialization
    // that calls itself (at the same width) is a clear "recursion isn't
    // supported" error, the same stance an ordinary function already
    // takes, rather than unbounded C++ recursion in this lowerer itself.
    std::unordered_set<std::string> specializing_names_;

    // While lowering one specialization's own body: every unconstrained
    // parameter's own lowercase name (more than one exactly when they
    // all had to agree on the same actual width, e.g. 'sel_suv_f's own
    // 't'/'f') and this specialization's concrete width, so an
    // attribute on any of them ('length/'low/'high, or a for loop's own
    // '<name>'range') resolves against a real number instead of
    // erroring as it would for a genuine runtime-unknown width. Saved
    // and restored around each specialization the same way loop_vars_
    // is, in case one specialization's body itself calls another.
    std::optional<std::pair<std::vector<std::string>, int>> unconstrained_param_width_;

    // The enclosing function's declared return type, so an ambiguous
    // literal 'return' picks the right reading (see lower_expr_as).
    // Saved/restored the same way unconstrained_param_width_ is.
    std::optional<ir::type> current_return_type_;

    // A for-generate's own loop variable, while lowering one unrolled
    // iteration of its body (lower_for_generate): a plain reference to
    // it resolves through the same chain lower_expr's 'name' case
    // already checks for constants_/generics_, folding to this
    // iteration's literal value -- it never reaches emitted text as a
    // real identifier, since the loop itself is fully unrolled, not
    // emitted as SV's own 'generate for' (see for_generate_decl's own
    // doc comment).
    std::unordered_map<std::string, long long> loop_vars_; // lowercase name

    // Every whole-signal driver (a concurrent assignment, or a process
    // that writes to it) seen so far, keyed lowercase. Checked once, in
    // run(), for real hardware's "exactly one driver" rule.
    std::unordered_map<std::string, std::vector<std::pair<int, int>>> driver_sites_;

    bool ok_ = true;
};

void lowerer::report(int line, int column, std::string message)
{
    diagnostics_.report(hb::common::severity::error, {file_name_, line, column},
                        std::move(message));
    ok_ = false;
}

const ir::type *lowerer::lookup(std::string_view name) const
{
    auto it = symbols_.find(to_lower(name));
    return it != symbols_.end() ? &it->second : nullptr;
}

void lowerer::declare(std::string_view name, ir::type t)
{
    std::string lname = to_lower(name);
    symbols_[lname] = t;
    spelling_[lname] = name;
}

// Checks `name` (case-insensitively) against every name declared so far
// anywhere in this module -- ports, signals and process-local variables
// all end up as SV declarations in the same module scope, so a collision
// between any two of them would be an invalid, silently-wrong emission
// rather than a VHDL-level error. Reports and returns false on collision.
bool lowerer::declare_unique(std::string_view name, int line, int column, std::string_view what)
{
    std::string lname = to_lower(name);
    if (!declared_names_.insert(lname).second) {
        report(line, column,
               std::format("{} name '{}' collides with another declaration in this module "
                           "(perhaps from a different process's local variable)",
                           what, name));
        return false;
    }
    return true;
}

// Copies `s` into arena-owned storage so the returned view stays valid
// for the IR's lifetime; used for names lowering invents (shadow copies,
// see lower_comb_process) that have no corresponding source-text span.
std::string_view lowerer::arena_string(const std::string &s)
{
    if (s.empty()) {
        return {};
    }
    char *data = arena_.allocate_bytes(s.size(), 1);
    std::memcpy(data, s.data(), s.size());
    return std::string_view(data, s.size());
}

// Resolves one range bound: `name` empty means `offset` is already the
// literal value (the common case); otherwise `name` must be a package
// constant visible here, and the bound is its value plus `offset`. A
// *generic* reference does not come through here -- see
// resolve_vector_width, which checks for one first and keeps the result
// symbolic instead of baking its default value into a number the way a
// package constant already (acceptably) is.
std::optional<int> lowerer::resolve_bound(std::string_view name, int offset, int line, int column)
{
    if (name.empty()) {
        return offset;
    }
    auto it = constants_.find(to_lower(name));
    if (it == constants_.end()) {
        report(line, column,
               std::format("undeclared constant '{}' (only an already-visible package "
                           "constant can appear in a range bound; a generic can only size a "
                           "vector's own width, as '<generic>[+N|-N] downto 0')",
                           name));
        return std::nullopt;
    }
    return static_cast<int>(it->second) + offset;
}

// Resolves a for-generate's own range bound (docs/CHECKLIST.md M4):
// unlike resolve_bound (used for a vector's or array's width, where
// baking a generic's value in would be a real, documented correctness
// gap -- see resolve_vector_width), a for-generate's own bound always
// gets baked in anyway, since the whole loop is unrolled at conversion
// time regardless (there is no symbolic form left to preserve in the
// output either way); so a generic, or an enclosing for-generate's own
// loop variable, is accepted here too, not just a package constant.
std::optional<int> lowerer::resolve_generate_bound(std::string_view name, int offset, int line,
                                                   int column)
{
    if (name.empty()) {
        return offset;
    }
    std::string lname = to_lower(name);
    auto cit = constants_.find(lname);
    if (cit != constants_.end()) {
        return static_cast<int>(cit->second) + offset;
    }
    auto git = generics_.find(lname);
    if (git != generics_.end()) {
        return static_cast<int>(git->second.value) + offset;
    }
    auto lit = loop_vars_.find(lname);
    if (lit != loop_vars_.end()) {
        return static_cast<int>(lit->second) + offset;
    }
    report(line, column,
           std::format("undeclared constant, generic or loop variable '{}' in a for-generate's "
                       "range",
                       name));
    return std::nullopt;
}

// A sequential for loop's own bound (see stmt_kind::for_loop's own doc
// comment): either the ordinary shape (delegated to
// resolve_generate_bound unchanged), or '<attribute_base>'length
// [+N|-N]', resolved against the unconstrained parameter currently
// being specialized -- the same stance resolve_vector_width's own
// `first_bound_attribute_base` handling already takes.
std::optional<int> lowerer::resolve_for_loop_bound(std::string_view name,
                                                   std::string_view attribute_base, int offset,
                                                   int line, int column)
{
    if (attribute_base.empty()) {
        return resolve_generate_bound(name, offset, line, column);
    }
    if (!is_unconstrained_param_name(to_lower(attribute_base))) {
        report(line, column,
               std::format("'{}'length' is only supported when '{}' is this function's own "
                           "unconstrained vector parameter",
                           attribute_base, attribute_base));
        return std::nullopt;
    }
    return unconstrained_param_width_->second + offset;
}

// A bound that has to be a general expression, e.g. '(d'length/4)-1'
// (a for loop's own bound or a constant-bounded slice read's): folded
// like lower_pow's own '**' operand, plus an unconstrained parameter's
// own '<name>'length/'high/'low while one is being specialized.
std::optional<int> lowerer::fold_bound_expr(const expr &e)
{
    constant_table fold_scope = constants_;
    for (const auto &[name, info] : generics_) {
        fold_scope[name] = info.value;
    }
    for (const auto &[name, value] : loop_vars_) {
        fold_scope[name] = value;
    }
    unconstrained_width_context unconstrained;
    if (unconstrained_param_width_) {
        unconstrained.names = &unconstrained_param_width_->first;
        unconstrained.width = unconstrained_param_width_->second;
    }
    std::optional<long long> folded = fold_const_expr(e, fold_scope, unconstrained);
    if (!folded) {
        report(e.line, e.column,
               "this bound must fold, at conversion time, to a literal, constant, generic, "
               "enclosing loop variable, or a '<param>'length/'high/'low expression on an "
               "unconstrained parameter currently being specialized");
        return std::nullopt;
    }
    return static_cast<int>(*folded);
}

// Whether `lname` (already lowercase) is one of the unconstrained
// parameters currently being specialized (see
// lower_function_specialization) -- more than one exactly when they
// all had to agree on the same actual width.
bool lowerer::is_unconstrained_param_name(std::string_view lname) const
{
    if (!unconstrained_param_width_) {
        return false;
    }
    const std::vector<std::string> &names = unconstrained_param_width_->first;
    return std::find(names.begin(), names.end(), lname) != names.end();
}

// Resolves a 'string' subtype's declared length: either the ordinary
// simple shape (same resolution resolve_vector_width uses), or the
// 'string'-only '<name>'length [+|-|*|/ N]' low bound, resolved against
// the unconstrained parameter being specialized. Always a clear error
// on failure -- there's no "couldn't resolve" fallback here.
std::optional<int> lowerer::resolve_string_length(const subtype_indication &t)
{
    std::optional<int> first =
        resolve_bound(t.first_bound_name, t.first_bound, t.first_bound_line, t.first_bound_column);
    if (!first) {
        return std::nullopt; // resolve_bound already reported why
    }
    if (t.has_constant_range) {
        std::optional<int> second = resolve_bound(t.second_bound_name, t.second_bound,
                                                  t.second_bound_line, t.second_bound_column);
        if (!second) {
            return std::nullopt;
        }
        return std::abs(*first - *second) + 1;
    }
    if (!is_unconstrained_param_name(to_lower(t.string_length_base))) {
        report(t.line, t.column,
               std::format("'{}'length' is only supported when '{}' is this function's own "
                           "unconstrained vector parameter",
                           t.string_length_base, t.string_length_base));
        return std::nullopt;
    }
    int width = unconstrained_param_width_->second;
    int second = width;
    switch (t.string_length_op) {
    case '+':
        second = width + t.string_length_operand;
        break;
    case '-':
        second = width - t.string_length_operand;
        break;
    case '*':
        second = width * t.string_length_operand;
        break;
    case '/':
        if (t.string_length_operand == 0) {
            report(t.line, t.column, "'length/0' in a 'string' bound: division by zero");
            return std::nullopt;
        }
        second = width / t.string_length_operand;
        break;
    default:
        break;
    }
    return std::abs(*first - second) + 1;
}

// Resolves a std_logic_vector/bit_vector/unsigned/signed subtype's
// width (`is_signed` is filled in by the caller): the plain
// literal/package-constant case `resolve_bound` already covers for both
// bounds, or -- new for this bullet -- a generic sizing the vector's own
// width, in exactly the one shape docs/PLAN.md's 'generic-width: keep'
// default is for: a generic name (optionally with a literal '+N'/'-N'
// offset) as the HIGH bound, and a plain literal 0 as the LOW bound,
// 'downto'. That shape keeps the result's width genuinely symbolic (a
// real SV 'parameter' still controls it, see ir::type::width_expr)
// instead of baking the generic's default value into a number that
// would silently stop tracking the parameter the moment anything ever
// specializes it differently. Anything else involving a generic
// (ascending, a non-zero low bound, a generic in the low bound, two
// generics) falls through to resolve_bound, whose own error already
// explains the one shape that is supported.
std::optional<ir::type> lowerer::resolve_vector_width(const subtype_indication &t)
{
    if (!t.first_bound_attribute_base.empty()) {
        // '<base>'length [+N|-N] downto ...': only resolvable while
        // '<base>' is the unconstrained parameter currently being
        // specialized (see lower_function_specialization).
        if (!is_unconstrained_param_name(to_lower(t.first_bound_attribute_base))) {
            report(t.first_bound_line, t.first_bound_column,
                   std::format("'{}'length' is only supported when '{}' is this function's own "
                               "unconstrained vector parameter",
                               t.first_bound_attribute_base, t.first_bound_attribute_base));
            return std::nullopt;
        }
        std::optional<int> second = resolve_bound(t.second_bound_name, t.second_bound,
                                                  t.second_bound_line, t.second_bound_column);
        if (!second) {
            return std::nullopt;
        }
        long long first = unconstrained_param_width_->second + t.first_bound;
        bool is_null_range = t.ascending ? (first > *second) : (first < *second);
        if (is_null_range) {
            report(t.line, t.column,
                   std::format("'{} {} {}' is a null range (zero elements, most likely the "
                               "bounds are swapped); this project has no zero-width signal or "
                               "port",
                               first, t.ascending ? "to" : "downto", *second));
            return std::nullopt;
        }
        return ir::type{static_cast<int>(std::abs(first - *second)) + 1, false, {}, 0, {}, {}};
    }
    if (!t.ascending && t.second_bound_name.empty() && t.second_bound == 0 &&
        !t.first_bound_name.empty()) {
        auto git = generics_.find(to_lower(t.first_bound_name));
        if (git != generics_.end()) {
            // `high` is the resolved HIGH bit index (the low bound is
            // always the literal 0 checked above), so the width is one
            // more than it, same as the general "abs(high - low) + 1"
            // below.
            long long high = git->second.value + t.first_bound;
            long long width = high + 1;
            if (width < 1) {
                report(t.first_bound_line, t.first_bound_column,
                       std::format("generic '{}' resolves to a width less than 1 with its "
                                   "default value",
                                   t.first_bound_name));
                return std::nullopt;
            }
            ir::type result{static_cast<int>(width), false, {}, 0, {}, {}};
            result.width_expr = arena_string(
                t.first_bound == 0 ? std::string(git->second.name)
                                   : std::format("{}{}{}", git->second.name,
                                                 t.first_bound > 0 ? "+" : "", t.first_bound));
            return result;
        }
    }
    std::optional<int> first =
        resolve_bound(t.first_bound_name, t.first_bound, t.first_bound_line, t.first_bound_column);
    std::optional<int> second = resolve_bound(t.second_bound_name, t.second_bound,
                                              t.second_bound_line, t.second_bound_column);
    if (!first || !second) {
        return std::nullopt;
    }
    // A reversed range is a null (zero-element) range in VHDL, not a
    // width to silently "fix" via abs() -- this project has no zero-
    // width shape to lower it to.
    bool is_null_range = t.ascending ? (*first > *second) : (*first < *second);
    if (is_null_range) {
        // t.line/column: t.first_bound_line is 0:0 for a plain literal
        // bound (only set for a named-constant one).
        report(t.line, t.column,
               std::format("'{} {} {}' is a null range (zero elements, most likely the bounds "
                           "are swapped); this project has no zero-width signal or port",
                           *first, t.ascending ? "to" : "downto", *second));
        return std::nullopt;
    }
    return ir::type{std::abs(*first - *second) + 1, false, {}, 0, {}, {}};
}

// Only the enumeration-type form reaches here (the parser rejects every
// other 'type' declaration). Literal order is encoding order (the first
// literal is 0), matching both VHDL's and SV's own default; the width is
// the smallest that fits (ceil(log2(count)), minimum 1 bit).
void lowerer::lower_type_decl(const type_decl &t)
{
    if (t.is_array) {
        lower_array_type_decl(t);
        return;
    }
    if (t.is_record) {
        lower_record_type_decl(t);
        return;
    }
    if (t.literals.empty()) {
        report(t.line, t.column,
               std::format("enumeration type '{}' needs at least one literal", t.name));
        return;
    }
    if (!declare_unique(t.name, t.line, t.column, "type")) {
        return;
    }
    int width = 1;
    while ((std::size_t{1} << width) < t.literals.size()) {
        ++width;
    }
    std::vector<std::string_view> spellings;
    for (const enum_literal &lit : t.literals) {
        if (!declare_unique(lit.name, lit.line, lit.column, "enumeration literal")) {
            continue;
        }
        spellings.push_back(lit.name);
        enum_literals_[to_lower(lit.name)] = lit.name;
    }
    enum_types_[to_lower(t.name)] = enum_info{t.name, width, std::move(spellings)};
}

// 'type <name> is array (<bound> to|downto <bound>) of <element>;'.
// `element` can be any subtype_indication lower_subtype already handles
// -- std_logic, a vector, or even a previously declared enumeration type
// -- so a memory of enum-typed words works the same way a plain one
// does, with no extra code.
void lowerer::lower_array_type_decl(const type_decl &t)
{
    if (!declare_unique(t.name, t.line, t.column, "type")) {
        return;
    }
    std::optional<int> first =
        resolve_bound(t.first_bound_name, t.first_bound, t.first_bound_line, t.first_bound_column);
    std::optional<int> second = resolve_bound(t.second_bound_name, t.second_bound,
                                              t.second_bound_line, t.second_bound_column);
    if (!first || !second) {
        return;
    }
    // Same null-range check as resolve_vector_width, and for the same
    // reason: a zero-element array type isn't a shape this project can
    // lower to SV.
    bool is_null_range = t.ascending ? (*first > *second) : (*first < *second);
    if (is_null_range) {
        // t.line/t.column (the declared type name's own location), not
        // t.first_bound_line: same reason as resolve_vector_width's own
        // identical check.
        report(t.line, t.column,
               std::format("'{} {} {}' is a null range (zero elements, most likely the bounds "
                           "are swapped); this project has no zero-element array type",
                           *first, t.ascending ? "to" : "downto", *second));
        return;
    }
    int depth = std::abs(*first - *second) + 1;
    std::optional<ir::type> element = lower_subtype(t.element_type);
    if (!element) {
        return;
    }
    if (element->array_depth > 0 || element->is_string) {
        report(t.line, t.column,
               std::format("array type '{}' can't have another array or VHDL's 'string' as its "
                           "element (only a single dimension of a fixed-width element is "
                           "supported)",
                           t.name));
        return;
    }
    array_types_[to_lower(t.name)] = array_info{depth, *element};
}

// 'type <name> is record <field> : <type>; ... end record;'. A field's
// name lives in its own record's namespace, not the module's flat one
// (SV struct members are always accessed as 'recordvar.field', so they
// can't collide with a signal or port the way a signal, port, variable,
// enum literal or type name all could) -- only the *type* name itself
// goes through declare_unique, and field names only need to be unique
// within their own record.
void lowerer::lower_record_type_decl(const type_decl &t)
{
    if (t.fields.empty()) {
        report(t.line, t.column, std::format("record type '{}' needs at least one field", t.name));
        return;
    }
    if (!declare_unique(t.name, t.line, t.column, "type")) {
        return;
    }
    std::unordered_set<std::string> seen;
    std::vector<std::tuple<std::string, std::string_view, ir::type>> fields;
    for (const record_field_decl &f : t.fields) {
        std::optional<ir::type> field_type = lower_subtype(f.type);
        if (!field_type) {
            continue;
        }
        if (field_type->array_depth > 0 || !field_type->record_type_name.empty() ||
            field_type->is_string) {
            report(f.line, f.column,
                   std::format("field '{}' can't be an array, another record, or VHDL's "
                               "'string' (an unpacked array or a dynamically-sized string can't "
                               "be a member of a packed struct, and a nested record isn't "
                               "supported yet)",
                               f.name));
            continue;
        }
        std::string lname = to_lower(f.name);
        if (!seen.insert(lname).second) {
            report(f.line, f.column,
                   std::format("field '{}' is declared more than once in record '{}'", f.name,
                               t.name));
            continue;
        }
        fields.emplace_back(lname, f.name, *field_type);
    }
    record_types_[to_lower(t.name)] = record_info{t.name, std::move(fields)};
}

std::optional<ir::type> lowerer::lower_subtype(const subtype_indication &t)
{
    std::string lname = to_lower(t.name);
    if (lname == "std_logic" || lname == "std_ulogic" || lname == "bit") {
        if (t.has_constant_range) {
            report(t.line, t.column, std::format("'{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        return ir::type{1, false, {}, 0, {}, {}};
    }
    if (lname == "boolean") {
        if (t.has_constant_range) {
            report(t.line, t.column, std::format("'{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        return ir::type{1, false, {}, 0, {}, {}};
    }
    if (lname == "integer" || lname == "natural" || lname == "positive") {
        // VHDL's own `integer` is at least 32-bit signed, and exactly 32
        // in GHDL (this project's own equivalence oracle); `natural`/
        // `positive` are just range-constrained subtypes of it, with no
        // range check attempted here (same stance entity generics already
        // take on these three types, see run()'s own generic loop).
        if (t.has_constant_range) {
            report(t.line, t.column, std::format("'{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        return ir::type{32, true, {}, 0, {}, {}};
    }
    if (lname == "character") {
        if (t.has_constant_range) {
            report(t.line, t.column, std::format("'{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        ir::type result{8, false, {}, 0, {}, {}};
        result.is_char = true;
        return result;
    }
    if (lname == "string") {
        // Maps to SV's own dynamic 'string'. Every string index elsewhere
        // in this project assumes the standard positive-indexed '(1 to N)'
        // form, validated below whenever a constraint parses at all.
        bool first_bound_is_plain_one = t.ascending && t.first_bound == 1 &&
                                        t.first_bound_name.empty() &&
                                        t.first_bound_attribute_base.empty();
        if ((t.has_constant_range || !t.string_length_base.empty()) && !first_bound_is_plain_one) {
            report(t.line, t.column,
                   "a 'string' range constraint is only supported as '(1 to N)' (the standard "
                   "positive-indexed form every string index in this project assumes)");
            return std::nullopt;
        }
        // The declared length only matters for pre-sizing a local before
        // an indexed write (SV's 'string' never auto-extends on one);
        // reused into `ir::type::width` below, 0 meaning "unresolved,
        // don't pre-size" -- correct only for a genuinely unconstrained
        // parameter, never written by index before the caller's value
        // arrives. A constraint that can't resolve is a clear error.
        std::optional<int> length;
        if (t.has_constant_range || !t.string_length_base.empty()) {
            length = resolve_string_length(t);
            if (!length) {
                return std::nullopt; // resolve_string_length already reported why
            }
        } else if (!t.constraint_text.empty()) {
            report(t.line, t.column,
                   "a 'string' local's own declared length must resolve to a known value at "
                   "conversion time (only '(1 to N)' or '(1 to <name>'length [+|-|*|/ N])' are "
                   "understood), needed to safely pre-size it in the generated SV before any "
                   "indexed write");
            return std::nullopt;
        }
        // 0, not the usual default of 1, is the right "no pre-size" width.
        ir::type result{0, false, {}, 0, {}, {}};
        result.is_string = true;
        if (length) {
            result.width = *length;
        }
        return result;
    }
    bool is_signed_type = lname == "signed";
    if (lname == "std_logic_vector" || lname == "std_ulogic_vector" || lname == "bit_vector" ||
        lname == "unsigned" || is_signed_type) {
        if (!t.has_constant_range) {
            report(t.line, t.column,
                   std::format("'{}' needs a range like (N downto 0) or (GENERIC-1 downto 0)",
                               t.name));
            return std::nullopt;
        }
        std::optional<ir::type> result = resolve_vector_width(t);
        if (!result) {
            return std::nullopt;
        }
        result->is_signed = is_signed_type;
        return result;
    }
    auto enum_it = enum_types_.find(lname);
    if (enum_it != enum_types_.end()) {
        if (t.has_constant_range) {
            report(t.line, t.column,
                   std::format("enumeration type '{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        ir::type result{enum_it->second.width, false, {}, 0, {}, {}};
        result.enum_type_name = enum_it->second.name;
        return result;
    }
    auto array_it = array_types_.find(lname);
    if (array_it != array_types_.end()) {
        if (t.has_constant_range) {
            report(t.line, t.column,
                   std::format("array type '{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        ir::type result = array_it->second.element;
        result.array_depth = array_it->second.depth;
        return result;
    }
    auto record_it = record_types_.find(lname);
    if (record_it != record_types_.end()) {
        if (t.has_constant_range) {
            report(t.line, t.column,
                   std::format("record type '{}' cannot have a range constraint", t.name));
            return std::nullopt;
        }
        ir::type result{};
        result.record_type_name = record_it->second.name;
        return result;
    }
    report(t.line, t.column,
           std::format("unsupported type '{}' (only std_logic, std_ulogic, bit, "
                       "std_logic_vector, std_ulogic_vector, bit_vector, unsigned, signed, "
                       "integer, natural, positive, boolean, character, string and a locally "
                       "declared enumeration, array or record type are supported until later "
                       "milestones)",
                       t.name));
    return std::nullopt;
}

ir::expr *lowerer::placeholder()
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::bit_const;
    node->text = "x";
    return node;
}

ir::expr *lowerer::lower_expr(const expr &e)
{
    switch (e.kind) {
    case expr_kind::name: {
        std::string lname = to_lower(e.text);
        if (!lookup(e.text)) {
            if (lname == "true" || lname == "false") {
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::bit_const;
                node->text = lname == "true" ? "1" : "0";
                return node;
            }
            auto constant = constants_.find(lname);
            if (constant != constants_.end()) {
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::int_const;
                node->text = arena_string(std::to_string(constant->second));
                return node;
            }
            auto literal = enum_literals_.find(lname);
            if (literal != enum_literals_.end()) {
                // Passed through verbatim, not resolved to a number: the
                // emitted SV 'typedef enum' declares this exact name as a
                // real identifier, which reads far better than a magic
                // number and keeps SV's own type checking on the value.
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::name;
                node->text = literal->second;
                return node;
            }
            auto generic = generics_.find(lname);
            if (generic != generics_.end()) {
                // Also passed through verbatim, not folded to its
                // default's number: it is a real SV 'parameter' in the
                // output (see ir::generic), so a plain reference to it
                // stays genuinely parameterized too, not just its own
                // width bound (ir::type::width_expr).
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::name;
                node->text = generic->second.name;
                return node;
            }
            auto record_const = record_constants_.find(lname);
            if (record_const != record_constants_.end()) {
                return lower_record_aggregate(*record_const->second.aggregate);
            }
            auto loop_var = loop_vars_.find(lname);
            if (loop_var != loop_vars_.end()) {
                // Unlike a generic, this *is* folded to a plain literal:
                // the loop itself is fully unrolled before this is ever
                // reached, so there is no identifier left in the output
                // for it to stay symbolic as (see loop_vars_'s own doc
                // comment).
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::int_const;
                node->text = arena_string(std::to_string(loop_var->second));
                return node;
            }
            report(e.line, e.column,
                   std::format("undeclared signal, port, constant, generic, loop variable or "
                               "enumeration literal '{}'",
                               e.text));
        }
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::name;
        auto shadow = raw_shadow_.find(lname);
        node->text = shadow != raw_shadow_.end() ? shadow->second : e.text;
        return node;
    }
    case expr_kind::bit_literal: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::bit_const;
        std::string_view mapped = e.text.size() == 3 ? map_bit_literal(e.text[1]) : "";
        if (mapped.empty()) {
            report(e.line, e.column, std::format("invalid std_logic value {}", e.text));
        } else {
            node->text = mapped;
        }
        return node;
    }
    case expr_kind::int_literal: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::int_const;
        node->text = e.text; // VHDL and SV both allow underscores: a direct passthrough works
        return node;
    }
    case expr_kind::vector_literal: {
        // e.text is the raw quoted spelling, e.g. "01xZ" (with the quotes);
        // each character is its own std_logic value under the same
        // nine-to-four-value mapping single-char literals use.
        std::string_view content =
            e.text.size() >= 2 ? e.text.substr(1, e.text.size() - 2) : std::string_view{};
        std::string mapped;
        mapped.reserve(content.size());
        bool all_valid = !content.empty();
        for (char c : content) {
            std::string_view m = map_bit_literal(c);
            if (m.empty()) {
                all_valid = false;
                break;
            }
            mapped += m;
        }
        if (!all_valid) {
            report(e.line, e.column, std::format("invalid std_logic vector literal {}", e.text));
            return placeholder();
        }
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::bit_vector_const;
        node->text = arena_string(mapped);
        return node;
    }
    case expr_kind::others_fill: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::fill;
        node->a = lower_expr(*e.a);
        if (node->a->kind != ir::expr_kind::bit_const) {
            report(e.line, e.column,
                   "a non-constant (others => ..) fill value is not supported yet");
        }
        return node;
    }
    case expr_kind::unary: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::unary;
        switch (e.uop) {
        case unary_op::logical_not:
            node->uop = ir::unary_op::logical_not;
            break;
        case unary_op::negate:
            node->uop = ir::unary_op::negate;
            break;
        }
        node->a = lower_expr(*e.a);
        return node;
    }
    case expr_kind::binary: {
        if (e.bop == binary_op::mod) {
            return lower_mod(e);
        }
        if (e.bop == binary_op::pow) {
            return lower_pow(e);
        }
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::binary;
        node->bop = map_binary_op(e.bop);
        node->a = lower_expr(*e.a);
        node->b = lower_expr(*e.b);
        return node;
    }
    case expr_kind::call: {
        std::string lcallee = to_lower(e.callee);
        // A call-shaped name that's actually a declared array signal is
        // an element read, 'mem(addr)'; the exact same shape on a plain
        // vector signal (not array_depth > 0: an ordinary
        // std_logic_vector/unsigned/signed, never enum or record) is
        // VHDL's own single-bit dynamic selection, 'vec(i)' -- the
        // common case a for-generate loop variable needs (see
        // for_generate_decl), unlike a constant-bounded slice
        // ('vec(7 downto 0)'), which is a different grammar shape
        // entirely (a range, not a call) handled elsewhere. Either way
        // VHDL has no separate indexing syntax, it looks exactly like a
        // function call, so this is checked before any of the builtin
        // function names below (a signal name can't collide with one of
        // those anyway, since they're never valid VHDL identifiers for
        // anything else).
        const ir::type *array_type = lookup(e.callee);
        // A 'string' is always indexable too (its own `width` is
        // meaningless, see lower_subtype), the same exception the
        // assignment-target side (lower_target_selector) takes.
        bool is_vector_bit_select = array_type && array_type->array_depth <= 0 &&
                                    array_type->enum_type_name.empty() &&
                                    array_type->record_type_name.empty() &&
                                    (array_type->width > 1 || array_type->is_string);
        if (array_type && (array_type->array_depth > 0 || is_vector_bit_select)) {
            if (e.args.size() != 1) {
                report(e.line, e.column,
                       std::format("'{}' needs exactly one index or bit position", e.callee));
                return placeholder();
            }
            auto *base = arena_.make<ir::expr>();
            base->kind = ir::expr_kind::name;
            auto shadow = raw_shadow_.find(lcallee);
            base->text = shadow != raw_shadow_.end() ? shadow->second : e.callee;
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::index;
            node->a = base;
            ir::expr *lowered_index = lower_expr(*e.args[0]);
            node->b = array_type->is_string ? to_zero_based(lowered_index) : lowered_index;
            return node;
        }
        if (lcallee == "unsigned" || lcallee == "std_logic_vector" ||
            lcallee == "std_ulogic_vector" || lcallee == "bit_vector") {
            if (e.args.size() != 1) {
                report(e.line, e.column,
                       std::format("'{}' expects exactly one argument", e.callee));
                return placeholder();
            }
            return lower_expr(*e.args[0]); // a transparent reinterpretation, nothing to emit
        }
        if (lcallee == "signed") {
            if (e.args.size() != 1) {
                report(e.line, e.column,
                       std::format("'{}' expects exactly one argument", e.callee));
                return placeholder();
            }
            // Unlike unsigned(..), this isn't a no-op: an undeclared-signed
            // SV value already behaves as unsigned, so making numeric_std's
            // signed semantics (sign-extension on widening, signed
            // comparison, ...) actually happen needs an explicit $signed().
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::signed_cast;
            node->a = lower_expr(*e.args[0]);
            return node;
        }
        if (lcallee == "resize") {
            return lower_resize(e);
        }
        if (lcallee == "abs") {
            return lower_abs(e);
        }
        if (lcallee == "shift_left" || lcallee == "shift_right") {
            if (e.args.size() != 2) {
                report(e.line, e.column,
                       std::format("'{}' expects exactly two arguments: a value and a shift "
                                   "count",
                                   e.callee));
                return placeholder();
            }
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::binary;
            // shift_left is always logical (fills with '0'); shift_right is
            // emitted as '>>>', which SV only treats as arithmetic
            // (sign-filling) for a $signed(..)-wrapped operand and as plain
            // logical otherwise -- exactly shift_right's own signed/unsigned
            // distinction, so no separate "logical shift_right" op is needed.
            node->bop = lcallee == "shift_left" ? ir::binary_op::shl : ir::binary_op::shr;
            node->a = lower_expr(*e.args[0]);
            node->b = lower_expr(*e.args[1]);
            return node;
        }
        if (lcallee == "rotate_left" || lcallee == "rotate_right") {
            return lower_rotate(e, lcallee == "rotate_left");
        }
        if (lcallee == "to_integer") {
            return lower_to_integer(e);
        }
        if (auto fn_it = functions_.find(lcallee); fn_it != functions_.end()) {
            if (e.args.size() != fn_it->second.param_count) {
                report(e.line, e.column,
                       std::format("'{}' takes {} argument(s), but this call has {}",
                                   fn_it->second.name, fn_it->second.param_count, e.args.size()));
                return placeholder();
            }
            std::vector<ir::expr *> args;
            args.reserve(e.args.size());
            for (std::size_t i = 0; i < e.args.size(); ++i) {
                // Each parameter's own declared type picks the right
                // literal reading for its argument (see lower_expr_as),
                // e.g. a quoted literal argument to a 'string' parameter.
                args.push_back(lower_expr_as(*e.args[i], fn_it->second.param_types[i]));
            }
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::call;
            node->text = fn_it->second.name; // the function's own declared spelling, not the
                                             // call site's (case-insensitive VHDL names, but
                                             // SV's are case-sensitive)
            node->args = hb::common::make_array<ir::expr *>(arena_, args);
            return node;
        }
        if (auto uc_it = unconstrained_functions_.find(lcallee);
            uc_it != unconstrained_functions_.end()) {
            return lower_unconstrained_call(e, *uc_it->second);
        }
        report(e.line, e.column,
               std::format("unknown function '{}' (no rule for it yet)", e.callee));
        return placeholder();
    }
    case expr_kind::attribute: {
        // 'length/'low/'high on the unconstrained parameter currently
        // being specialized (see lower_function_specialization):
        // resolved against its real, now-known width, the same "0 to
        // width-1" indexing this project already uses for every vector
        // everywhere else (see is_vector_family_type_name's own doc
        // comment).
        if (is_unconstrained_param_name(to_lower(e.text))) {
            std::string lattr = to_lower(e.callee);
            int width = unconstrained_param_width_->second;
            std::optional<long long> value;
            if (lattr == "length") {
                value = width;
            } else if (lattr == "high") {
                value = width - 1;
            } else if (lattr == "low") {
                value = 0;
            }
            if (value) {
                auto *node = arena_.make<ir::expr>();
                node->kind = ir::expr_kind::int_const;
                node->text = arena_string(std::to_string(*value));
                return node;
            }
        }
        report(e.line, e.column,
               std::format("'{}' is only understood as part of a clock-edge condition, or as "
                           "'length/'low/'high on an unconstrained function parameter",
                           e.callee));
        return placeholder();
    }
    case expr_kind::cond: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::cond;
        node->a = lower_expr(*e.a);
        node->b = lower_expr(*e.b);
        node->c = e.c ? lower_expr(*e.c) : placeholder(); // e.c is null only after a parse error
        return node;
    }
    case expr_kind::field: {
        // Only one level deep ('a.field', not 'a.b.c'): the parser only
        // ever builds this with a plain name as the base (see
        // parse_name_or_call_or_attribute), so this is always true, not
        // a real restriction being checked here.
        std::string lname = to_lower(e.a->text);
        const ir::type *base_type = lookup(e.a->text);
        if (!base_type || base_type->record_type_name.empty()) {
            report(e.line, e.column,
                   std::format("'{}' is not a record: it has no fields", e.a->text));
            return placeholder();
        }
        auto record_it = record_types_.find(to_lower(base_type->record_type_name));
        bool found = false;
        for (const auto &[field_lname, field_name, field_type] : record_it->second.fields) {
            if (field_lname == to_lower(e.text)) {
                found = true;
                break;
            }
        }
        if (!found) {
            report(
                e.line, e.column,
                std::format("record type '{}' has no field '{}'", record_it->second.name, e.text));
            return placeholder();
        }
        auto *base = arena_.make<ir::expr>();
        base->kind = ir::expr_kind::name;
        auto shadow = raw_shadow_.find(lname);
        base->text = shadow != raw_shadow_.end() ? shadow->second : e.a->text;
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::field;
        node->a = base;
        node->text = e.text;
        return node;
    }
    case expr_kind::array_aggregate:
        // Only ever built by parse_initial_value, for a signal's own
        // ':=' default; lower_block_contents's own signal-declaration
        // loop consumes that directly (lower_array_initial_value), never
        // through this general expression lowerer.
        report(e.line, e.column,
               "a parenthesized element list ('(v0, v1, ..)') is only supported as a memory "
               "signal's own initial value, not here");
        return placeholder();
    case expr_kind::record_aggregate:
        return lower_record_aggregate(e);
    case expr_kind::slice_read:
        return lower_slice_read(e);
    }
    return placeholder(); // unreachable
}

// VHDL 'mod' takes the sign of the *right* operand; SV has only one
// "%"-shaped operator, matching VHDL 'rem' (sign of the left operand).
// The textbook "floor-mod from rem" identity, ((a % b) + b) % b, is only
// exact under infinite-precision arithmetic: in fixed-width two's-
// complement hardware, the intermediate (a % b) + b can itself overflow
// on exactly the inputs where no correction was even needed (a and b
// already the same sign), silently corrupting the result -- a real bug
// a previous version of this function had, caught by `make equiv`'s
// formal check, not by hand-picked simulation vectors.
//
// The correct, overflow-free fix only adds b when a correction is
// actually required (r = a rem b is non-zero and its sign differs from
// b's): r and b then have *opposite* signs, so |r + b| < |b| always --
// strictly smaller in magnitude than b itself, which is representable,
// so the addition can never overflow.
ir::expr *lowerer::lower_record_aggregate(const expr &e)
{
    std::vector<ir::expr *> values;
    for (expr *v : e.args) {
        values.push_back(lower_expr(*v));
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::record_construct;
    node->args = hb::common::make_array<ir::expr *>(arena_, values);
    std::vector<std::string_view> names(e.field_names.begin(), e.field_names.end());
    node->field_names = hb::common::make_array<std::string_view>(arena_, names);
    return node;
}

// A constant-bounded slice read, e.g. 'd(hi downto lo)' as a call
// argument: both bounds are folded with fold_bound_expr. Only a plain
// vector-family name (never an enum, record, memory or 'string') is
// accepted as the base.
ir::expr *lowerer::lower_slice_read(const expr &e)
{
    const ir::type *t = lookup(e.a->text);
    if (!t) {
        report(e.line, e.column, std::format("undeclared signal or port '{}'", e.a->text));
        return placeholder();
    }
    if (!t->enum_type_name.empty() || !t->record_type_name.empty() || t->array_depth > 0 ||
        t->is_string) {
        report(e.line, e.column, std::format("'{}' can't be sliced", e.a->text));
        return placeholder();
    }
    std::optional<int> first = fold_bound_expr(*e.b);
    std::optional<int> second = fold_bound_expr(*e.c);
    if (!first || !second) {
        return placeholder();
    }
    int hi = e.slice_ascending ? *second : *first;
    int lo = e.slice_ascending ? *first : *second;
    if (hi < lo) {
        report(e.line, e.column,
               std::format("'{} {} {}' is a null or reversed slice range", *first,
                           e.slice_ascending ? "to" : "downto", *second));
        return placeholder();
    }
    auto *base = arena_.make<ir::expr>();
    base->kind = ir::expr_kind::name;
    auto shadow = raw_shadow_.find(to_lower(e.a->text));
    base->text = shadow != raw_shadow_.end() ? shadow->second : e.a->text;
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::slice;
    node->a = base;
    node->slice_hi = hi;
    node->slice_lo = lo;
    return node;
}

// '**' only ever lowers when both sides fold, at conversion time, to a
// literal, constant, generic or already-unrolled loop variable (the
// same `fold_scope` lower_if_generate's own condition folding uses):
// there is no synthesizable SV operator for a general runtime power.
ir::expr *lowerer::lower_pow(const expr &e)
{
    constant_table fold_scope = constants_;
    for (const auto &[name, info] : generics_) {
        fold_scope[name] = info.value;
    }
    for (const auto &[name, value] : loop_vars_) {
        fold_scope[name] = value;
    }
    std::optional<long long> folded = fold_const_expr(e, fold_scope);
    if (!folded) {
        report(e.line, e.column,
               "'**' must fold, at conversion time, to a literal, constant, generic or loop "
               "variable on both sides (general runtime exponentiation has no synthesizable "
               "SV equivalent)");
        return placeholder();
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::int_const;
    node->text = arena_string(std::to_string(*folded));
    return node;
}

ir::expr *lowerer::lower_mod(const expr &e)
{
    ir::expr *a = lower_expr(*e.a);
    ir::expr *b = lower_expr(*e.b);

    auto zero = [&] {
        auto *z = arena_.make<ir::expr>();
        z->kind = ir::expr_kind::int_const;
        z->text = "0";
        return z;
    };

    auto *r = arena_.make<ir::expr>();
    r->kind = ir::expr_kind::binary;
    r->bop = ir::binary_op::rem;
    r->a = a;
    r->b = b;

    auto *r_nonzero = arena_.make<ir::expr>();
    r_nonzero->kind = ir::expr_kind::binary;
    r_nonzero->bop = ir::binary_op::neq;
    r_nonzero->a = r;
    r_nonzero->b = zero();

    auto *r_negative = arena_.make<ir::expr>();
    r_negative->kind = ir::expr_kind::binary;
    r_negative->bop = ir::binary_op::lt;
    r_negative->a = r;
    r_negative->b = zero();

    auto *b_negative = arena_.make<ir::expr>();
    b_negative->kind = ir::expr_kind::binary;
    b_negative->bop = ir::binary_op::lt;
    b_negative->a = b;
    b_negative->b = zero();

    auto *signs_differ = arena_.make<ir::expr>();
    signs_differ->kind = ir::expr_kind::binary;
    signs_differ->bop = ir::binary_op::logical_xor;
    signs_differ->a = r_negative;
    signs_differ->b = b_negative;

    auto *needs_correction = arena_.make<ir::expr>();
    needs_correction->kind = ir::expr_kind::binary;
    needs_correction->bop = ir::binary_op::logical_and;
    needs_correction->a = r_nonzero;
    needs_correction->b = signs_differ;

    auto *r_plus_b = arena_.make<ir::expr>();
    r_plus_b->kind = ir::expr_kind::binary;
    r_plus_b->bop = ir::binary_op::add;
    r_plus_b->a = r;
    r_plus_b->b = b;

    auto *result = arena_.make<ir::expr>();
    result->kind = ir::expr_kind::cond;
    result->a = needs_correction;
    result->b = r_plus_b;
    result->c = r;
    return result;
}

// Finds the width and effective signedness of `e`, for 'resize' (which
// needs to know how many bits to add or drop). Only a bare name,
// optionally wrapped in a single unsigned(..)/signed(..) cast -- by far
// the common case in real RTL -- is supported; nullopt means "don't
// know", and the caller reports that as an error rather than guessing.
std::optional<lowerer::operand_info> lowerer::resolve_operand_info(const expr &e)
{
    if (e.kind == expr_kind::name) {
        const ir::type *t = lookup(e.text);
        if (!t || !t->enum_type_name.empty() || !t->width_expr.empty()) {
            // An enumeration type is never a valid numeric operand; nor
            // is a generic-dependent width -- resize/rotate/abs's sign-
            // bit slice all need to bake a real bit index into the
            // output text, which would silently stop tracking the
            // generic the moment it's ever specialized differently (the
            // same reasoning resolve_vector_width documents).
            return std::nullopt;
        }
        return operand_info{t->width, t->is_signed};
    }
    if (e.kind == expr_kind::field) {
        // A record field read (e.g. 'ctrl.idx'): same width/signedness
        // restrictions as a plain name above, just looked up through
        // the base record's own field list instead of symbols_ directly.
        const ir::type *base_type = lookup(e.a->text);
        if (!base_type || base_type->record_type_name.empty()) {
            return std::nullopt;
        }
        auto record_it = record_types_.find(to_lower(base_type->record_type_name));
        if (record_it == record_types_.end()) {
            return std::nullopt;
        }
        for (const auto &[field_lname, field_name, field_type] : record_it->second.fields) {
            if (field_lname == to_lower(e.text)) {
                if (!field_type.enum_type_name.empty() || !field_type.width_expr.empty()) {
                    return std::nullopt;
                }
                return operand_info{field_type.width, field_type.is_signed};
            }
        }
        return std::nullopt;
    }
    if (e.kind == expr_kind::call) {
        // An array-element read (e.g. 'mem(0)'), the same shape
        // lower_expr's own is_vector_bit_select check already
        // recognizes, resolved to that array's own element type.
        if (const ir::type *arr_type = lookup(e.callee);
            arr_type && arr_type->array_depth > 0 && e.args.size() == 1) {
            if (!arr_type->enum_type_name.empty() || !arr_type->width_expr.empty()) {
                return std::nullopt;
            }
            return operand_info{arr_type->width, arr_type->is_signed};
        }
        if (e.args.size() != 1) {
            return std::nullopt;
        }
        std::string lcallee = to_lower(e.callee);
        std::optional<operand_info> inner = resolve_operand_info(*e.args[0]);
        if (!inner) {
            return std::nullopt;
        }
        if (lcallee == "unsigned") {
            return operand_info{inner->width, false};
        }
        if (lcallee == "signed") {
            return operand_info{inner->width, true};
        }
    }
    return std::nullopt;
}

// numeric_std's resize: zero/sign-extends (per is_signed) or truncates
// `arg` to `new_width` bits. SV has no equivalent built-in, so this
// builds the result from slice/replicate/concat IR nodes.
ir::expr *lowerer::lower_resize(const expr &e)
{
    if (e.args.size() != 2) {
        report(e.line, e.column, "'resize' expects exactly two arguments: a value and a width");
        return placeholder();
    }
    if (e.args[1]->kind != expr_kind::int_literal) {
        report(e.args[1]->line, e.args[1]->column,
               "'resize''s width argument must be a constant integer literal; a generic's "
               "value is not accepted here yet");
        return placeholder();
    }
    std::optional<operand_info> info = resolve_operand_info(*e.args[0]);
    if (!info) {
        report(e.args[0]->line, e.args[0]->column,
               "'resize''s first argument must be a signal or port name (optionally wrapped in "
               "unsigned(..)/signed(..)) so its width is known; general expressions aren't "
               "supported yet");
        return placeholder();
    }
    int new_width = parse_int_literal(e.args[1]->text);
    int old_width = info->width;
    bool is_signed = info->is_signed;
    ir::expr *arg = lower_expr(*e.args[0]);

    if (new_width == old_width) {
        return arg;
    }
    if (new_width > old_width) {
        int pad = new_width - old_width;
        ir::expr *pad_bit;
        if (is_signed) {
            auto *sign_bit = arena_.make<ir::expr>();
            sign_bit->kind = ir::expr_kind::slice;
            sign_bit->a = arg;
            sign_bit->slice_hi = old_width - 1;
            sign_bit->slice_lo = old_width - 1;
            pad_bit = sign_bit;
        } else {
            auto *zero = arena_.make<ir::expr>();
            zero->kind = ir::expr_kind::bit_const;
            zero->text = "0";
            pad_bit = zero;
        }
        auto *rep = arena_.make<ir::expr>();
        rep->kind = ir::expr_kind::replicate;
        rep->a = pad_bit;
        rep->replicate_count = pad;

        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::binary;
        node->bop = ir::binary_op::concat;
        node->a = rep;
        node->b = arg;
        return node;
    }

    // Truncating. For unsigned, just the low new_width bits. For signed,
    // numeric_std's resize keeps the *original* sign bit plus the low
    // new_width-1 bits -- not simply the low new_width bits, which could
    // silently change the sign if the dropped bits didn't all match it.
    if (!is_signed || new_width == 1) {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::slice;
        node->a = arg;
        node->slice_hi = is_signed ? old_width - 1 : new_width - 1;
        node->slice_lo = is_signed ? old_width - 1 : 0;
        return node;
    }
    auto *sign_bit = arena_.make<ir::expr>();
    sign_bit->kind = ir::expr_kind::slice;
    sign_bit->a = arg;
    sign_bit->slice_hi = old_width - 1;
    sign_bit->slice_lo = old_width - 1;

    auto *low_bits = arena_.make<ir::expr>();
    low_bits->kind = ir::expr_kind::slice;
    low_bits->a = arg;
    low_bits->slice_hi = new_width - 2;
    low_bits->slice_lo = 0;

    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::binary;
    node->bop = ir::binary_op::concat;
    node->a = sign_bit;
    node->b = low_bits;
    return node;
}

// numeric_std's abs is only defined for SIGNED; unlike resize, no sized
// value needs resolving beyond the sign bit, but that still needs a
// known width (hence the same name-or-cast-of-a-name requirement as
// resize). Built as 'sign_bit ? -arg : arg': SV treats the 1-bit sign
// slice directly as a boolean condition.
ir::expr *lowerer::lower_abs(const expr &e)
{
    if (e.args.size() != 1) {
        report(e.line, e.column, "'abs' expects exactly one argument");
        return placeholder();
    }
    std::optional<operand_info> info = resolve_operand_info(*e.args[0]);
    if (!info || !info->is_signed) {
        report(e.args[0]->line, e.args[0]->column,
               "'abs''s argument must be a signed signal or port name (optionally wrapped in "
               "signed(..)) so its width is known; unsigned values and general expressions "
               "aren't supported yet");
        return placeholder();
    }
    ir::expr *arg = lower_expr(*e.args[0]);

    auto *sign_bit = arena_.make<ir::expr>();
    sign_bit->kind = ir::expr_kind::slice;
    sign_bit->a = arg;
    sign_bit->slice_hi = info->width - 1;
    sign_bit->slice_lo = info->width - 1;

    auto *negated = arena_.make<ir::expr>();
    negated->kind = ir::expr_kind::unary;
    negated->uop = ir::unary_op::negate;
    negated->a = arg;

    auto *result = arena_.make<ir::expr>();
    result->kind = ir::expr_kind::cond;
    result->a = sign_bit;
    result->b = negated;
    result->c = arg;
    return result;
}

// numeric_std's rotate_left/rotate_right. SV has no rotate operator, so
// this builds the result from slice/concat, which needs the rotate
// amount to be a constant known now -- unlike shift_left/shift_right
// (plain SV '<<'/'>>>'), which accept any expression as the count.
ir::expr *lowerer::lower_rotate(const expr &e, bool is_left)
{
    if (e.args.size() != 2) {
        report(e.line, e.column,
               std::format("'{}' expects exactly two arguments: a value and a rotate count",
                           e.callee));
        return placeholder();
    }
    if (e.args[1]->kind != expr_kind::int_literal) {
        report(e.args[1]->line, e.args[1]->column,
               std::format("'{}''s rotate count must be a constant integer literal; a "
                           "generic's value is not accepted here yet",
                           e.callee));
        return placeholder();
    }
    std::optional<operand_info> info = resolve_operand_info(*e.args[0]);
    if (!info) {
        report(e.args[0]->line, e.args[0]->column,
               std::format("'{}''s first argument must be a signal or port name (optionally "
                           "wrapped in unsigned(..)/signed(..)) so its width is known; general "
                           "expressions aren't supported yet",
                           e.callee));
        return placeholder();
    }
    int width = info->width;
    int amount = parse_int_literal(e.args[1]->text) % width;
    if (amount < 0) {
        amount += width; // defensive: COUNT is NATURAL, so this shouldn't happen
    }
    ir::expr *arg = lower_expr(*e.args[0]);
    if (amount == 0) {
        return arg;
    }
    // rotate_left by n: arg's low (width-n) bits become the result's new
    // high bits, and arg's top n bits (the ones that "fall off" the left
    // end) become the result's new low bits. rotate_right by n is the
    // same with the boundary at n instead of (width-n). Either way the
    // concat order is the same: {new high bits, new low bits}.
    int boundary = is_left ? width - amount : amount;

    auto *new_high_bits = arena_.make<ir::expr>();
    new_high_bits->kind = ir::expr_kind::slice;
    new_high_bits->a = arg;
    new_high_bits->slice_hi = boundary - 1;
    new_high_bits->slice_lo = 0;

    auto *new_low_bits = arena_.make<ir::expr>();
    new_low_bits->kind = ir::expr_kind::slice;
    new_low_bits->a = arg;
    new_low_bits->slice_hi = width - 1;
    new_low_bits->slice_lo = boundary;

    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::binary;
    node->bop = ir::binary_op::concat;
    node->a = new_high_bits;
    node->b = new_low_bits;
    return node;
}

// numeric_std's 'to_integer' is the real, required way to turn a vector
// into something usable as an array index (VHDL's own array index type
// is 'integer', never 'std_logic_vector'/'unsigned'/'signed' directly) --
// but a real 'integer' type, usable generally, is broader M4 territory
// (docs/CHECKLIST.md). This narrowly recognizes just the one shape real
// RTL actually needs: 'to_integer' applied directly to 'unsigned(..)' or
// 'signed(..)'. An unsigned vector's own bits already *are* its integer
// value in SV (array indexing, like any other context, reads it that
// way), so 'to_integer(unsigned(x))' needs no node of its own, just x
// itself; 'to_integer(signed(x))' becomes '$signed(x)', the same cast
// 'signed(..)' alone already produces, so indexing (or anything else)
// sees it as negative-capable. Anything else -- 'to_integer' of a bare
// vector with no sign cast, or of a general expression -- is an error:
// it would need VHDL's implicit unsigned-vector-to-integer conversion,
// which doesn't exist without a real integer type to convert *to*.
ir::expr *lowerer::lower_to_integer(const expr &e)
{
    if (e.args.size() != 1) {
        report(e.line, e.column, "'to_integer' expects exactly one argument");
        return placeholder();
    }
    const expr &arg = *e.args[0];
    if (arg.kind == expr_kind::call && arg.args.size() == 1) {
        std::string inner = to_lower(arg.callee);
        if (inner == "unsigned") {
            return lower_expr(*arg.args[0]);
        }
        if (inner == "signed") {
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::signed_cast;
            node->a = lower_expr(*arg.args[0]);
            return node;
        }
    }
    report(e.line, e.column,
           "'to_integer' is only understood directly wrapping 'unsigned(..)' or 'signed(..)' "
           "(e.g. as an array index); a general integer value needs a real integer type (M4)");
    return placeholder();
}

// A double-quoted literal's text, read as a plain SV string value
// instead of the usual std_logic_vector interpretation (see
// lower_expr_as). Unescapes VHDL's doubled-quote convention.
ir::expr *lowerer::lower_string_literal(const expr &e)
{
    std::string_view content =
        e.text.size() >= 2 ? e.text.substr(1, e.text.size() - 2) : std::string_view{};
    std::string unescaped;
    unescaped.reserve(content.size());
    for (std::size_t i = 0; i < content.size(); ++i) {
        unescaped += content[i];
        if (content[i] == '"' && i + 1 < content.size() && content[i + 1] == '"') {
            ++i; // skip the second half of a doubled, escaped quote
        }
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::string_const;
    node->text = arena_string(unescaped);
    return node;
}

// A single-quoted literal's character, read as its plain ASCII code
// instead of the usual std_ulogic nine-value mapping (see
// lower_expr_as).
ir::expr *lowerer::lower_char_literal(const expr &e)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::int_const;
    char c = e.text.size() == 3 ? e.text[1] : '\0';
    node->text = arena_string(std::to_string(static_cast<int>(static_cast<unsigned char>(c))));
    return node;
}

// Lowers `e` with `expected`'s type as context, to pick between the two
// readings a bare quoted literal's spelling can't tell apart alone
// (string/character vs. std_logic_vector/std_ulogic). Falls through to
// lower_expr unchanged for everything else.
ir::expr *lowerer::lower_expr_as(const expr &e, const ir::type &expected)
{
    if (expected.is_string && e.kind == expr_kind::vector_literal) {
        return lower_string_literal(e);
    }
    if (expected.is_char && e.kind == expr_kind::bit_literal) {
        return lower_char_literal(e);
    }
    return lower_expr(e);
}

// A VHDL 'string' indexes from 1; SV's own 'string' indexes from 0 --
// adjusted here once for both the read and write call sites.
ir::expr *lowerer::to_zero_based(ir::expr *one_based_index)
{
    auto *one = arena_.make<ir::expr>();
    one->kind = ir::expr_kind::int_const;
    one->text = "1";
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::binary;
    node->bop = ir::binary_op::sub;
    node->a = one_based_index;
    node->b = one;
    return node;
}

// Validates an assignment target, plain ('target') or indexed
// ('target(index)'), and returns the lowered index expression -- or
// nullptr, for a plain target with no index at all, *or* after an error
// already reported here (an undeclared name, an index on a non-array,
// or a missing index on an array); the two nullptr cases are never told
// apart because a real error already poisons ok_, which run() checks
// before anything downstream would see the difference.
lowerer::target_selector lowerer::lower_target_selector(std::string_view target, const expr *index,
                                                        std::string_view field, int line,
                                                        int column)
{
    const ir::type *t = lookup(target);
    if (!t) {
        report(line, column, std::format("undeclared signal or port '{}'", target));
        return {};
    }
    if (!field.empty()) {
        if (t->record_type_name.empty()) {
            report(line, column, std::format("'{}' is not a record: it has no fields", target));
            return {};
        }
        auto record_it = record_types_.find(to_lower(t->record_type_name));
        bool found = false;
        for (const auto &[field_lname, field_name, field_type] : record_it->second.fields) {
            if (field_lname == to_lower(field)) {
                found = true;
                break;
            }
        }
        if (!found) {
            report(
                line, column,
                std::format("record type '{}' has no field '{}'", record_it->second.name, field));
            return {};
        }
        return target_selector{nullptr, field};
    }
    if (index && t->array_depth <= 0) {
        // The same single-bit dynamic selection the read side (lower_expr's
        // 'call' case) accepts on a plain vector target too, e.g.
        // 'vec(i) <= ..;' -- never on a scalar, an enum or a record (which
        // all use '.field' instead, or have no element at all to select);
        // a 'string' target is always indexable regardless of `width`
        // (meaningless for it, see lower_subtype), the same exception the
        // read side takes.
        if (!t->enum_type_name.empty() || !t->record_type_name.empty() ||
            (t->width <= 1 && !t->is_string)) {
            report(line, column, std::format("'{}' can't be indexed", target));
            return {};
        }
    }
    if (!index && t->array_depth > 0) {
        report(line, column,
               std::format("array signal '{}' needs an index, e.g. '{}(i)'", target, target));
        return {};
    }
    if (!index) {
        return target_selector{nullptr, {}};
    }
    ir::expr *lowered_index = lower_expr(*index);
    if (t->is_string) {
        lowered_index = to_zero_based(lowered_index);
    }
    return target_selector{lowered_index, {}};
}

ir::stmt *lowerer::lower_stmt(const stmt &s)
{
    auto *node = arena_.make<ir::stmt>();
    switch (s.kind) {
    case stmt_kind::assign: {
        node->kind = ir::stmt_kind::assign;
        node->is_variable = s.is_variable;
        node->target = s.target;
        target_selector sel = lower_target_selector(s.target, s.index, s.field, s.line, s.column);
        node->index = sel.index;
        node->field = sel.field;
        // A whole-variable target's type picks the right literal reading
        // (see lower_expr_as); an indexed/field target is a single
        // element, not the whole aggregate `lookup` resolves to.
        const ir::type *target_type = (!s.index && s.field.empty()) ? lookup(s.target) : nullptr;
        node->value = target_type ? lower_expr_as(*s.value, *target_type) : lower_expr(*s.value);
        return node;
    }
    case stmt_kind::if_stmt: {
        node->kind = ir::stmt_kind::if_stmt;
        std::vector<ir::if_branch> branches;
        for (const if_branch &b : s.branches) {
            ir::if_branch ib;
            ib.condition = b.condition ? lower_expr(*b.condition) : nullptr;
            ib.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
            branches.push_back(ib);
        }
        node->branches = hb::common::make_array<ir::if_branch>(arena_, branches);
        return node;
    }
    case stmt_kind::case_stmt: {
        node->kind = ir::stmt_kind::case_stmt;
        node->selector = lower_expr(*s.selector);
        std::vector<ir::case_choice> choices;
        for (const case_choice &c : s.cases) {
            ir::case_choice ic;
            ic.is_others = c.is_others;
            std::vector<ir::expr *> values;
            values.reserve(c.values.size());
            for (expr *v : c.values) {
                values.push_back(lower_expr(*v));
            }
            ic.values = hb::common::make_array<ir::expr *>(arena_, values);
            ic.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(c.body));
            choices.push_back(ic);
        }
        node->cases = hb::common::make_array<ir::case_choice>(arena_, choices);
        return node;
    }
    case stmt_kind::wait_until:
        report(s.line, s.column,
               "'wait' is only supported as the single leading statement of a process with no "
               "sensitivity list ('wait until <clock edge>')");
        node->kind = ir::stmt_kind::assign;
        node->value = placeholder();
        return node;
    case stmt_kind::assert_stmt:
        node->kind = ir::stmt_kind::assert_stmt;
        node->value = lower_expr(*s.value);
        node->assert_message =
            s.assert_has_message ? s.assert_message : std::string_view("Assertion violation.");
        node->assert_severity = map_severity_level(s.assert_severity);
        return node;
    case stmt_kind::return_stmt:
        node->kind = ir::stmt_kind::return_stmt;
        // s.value is null only after a bare 'return;' was already
        // reported; current_return_type_ picks the right literal reading.
        node->value = !s.value               ? placeholder()
                      : current_return_type_ ? lower_expr_as(*s.value, *current_return_type_)
                                             : lower_expr(*s.value);
        return node;
    case stmt_kind::for_loop:
        // Always expanded directly by lower_stmts below (unrolling
        // produces more than one ir::stmt per for_loop statement, which
        // a single-node return here can't); never actually reached.
        node->kind = ir::stmt_kind::assign;
        node->value = placeholder();
        return node;
    }
    return node; // unreachable
}

// Fully unrolls a sequential for-loop (see stmt_kind::for_loop's own
// doc comment), the exact same bound-resolving and loop_vars_ save/
// restore lower_for_generate already uses -- the only difference is
// appending each iteration's lowered body directly to `out`, since a
// sequential loop's body is an ordinary flat statement list, not a
// generate body's own assigns/instances pair.
void lowerer::lower_for_loop_stmt(const stmt &s, std::vector<ir::stmt *> &out)
{
    std::optional<int> first;
    std::optional<int> second;
    bool ascending = s.loop_ascending;
    if (!s.loop_range_attribute_base.empty()) {
        // '<name>'range': only resolvable when '<name>' is the
        // unconstrained parameter currently being specialized -- the
        // same "0 to width-1" indexing lower_expr's own 'length/'low/
        // 'high handling already uses for it.
        if (is_unconstrained_param_name(to_lower(s.loop_range_attribute_base))) {
            ascending = true;
            first = 0;
            second = unconstrained_param_width_->second - 1;
        } else {
            report(s.line, s.column,
                   std::format("'{}'range' is only supported when '{}' is this function's own "
                               "unconstrained vector parameter",
                               s.loop_range_attribute_base, s.loop_range_attribute_base));
            return;
        }
    } else {
        first = s.loop_first_bound_expr
                    ? fold_bound_expr(*s.loop_first_bound_expr)
                    : resolve_for_loop_bound(s.loop_first_bound_name,
                                             s.loop_first_bound_attribute_base, s.loop_first_bound,
                                             s.loop_first_bound_line, s.loop_first_bound_column);
        second =
            s.loop_second_bound_expr
                ? fold_bound_expr(*s.loop_second_bound_expr)
                : resolve_for_loop_bound(s.loop_second_bound_name,
                                         s.loop_second_bound_attribute_base, s.loop_second_bound,
                                         s.loop_second_bound_line, s.loop_second_bound_column);
    }
    if (!first || !second) {
        return;
    }
    std::string lvar = to_lower(s.loop_var);
    std::optional<long long> previous;
    auto previous_it = loop_vars_.find(lvar);
    if (previous_it != loop_vars_.end()) {
        previous = previous_it->second;
    }
    if (ascending) {
        for (int i = *first; i <= *second; ++i) {
            loop_vars_[lvar] = i;
            std::vector<ir::stmt *> body = lower_stmts(s.body);
            out.insert(out.end(), body.begin(), body.end());
        }
    } else {
        for (int i = *first; i >= *second; --i) {
            loop_vars_[lvar] = i;
            std::vector<ir::stmt *> body = lower_stmts(s.body);
            out.insert(out.end(), body.begin(), body.end());
        }
    }
    if (previous) {
        loop_vars_[lvar] = *previous;
    } else {
        loop_vars_.erase(lvar);
    }
}

// A call to a function with a genuinely unconstrained vector parameter
// (see unconstrained_functions_'s own doc comment): resolves that
// parameter's actual width from this call's own argument (the same
// resolve_operand_info an ordinary resize(..)/signed(..) call already
// uses), then lowers (or reuses, if some earlier call already needed
// this exact function/width pair) one concrete-width specialization of
// it -- real VHDL's own per-call-site resolution, done once per
// distinct width actually used, not once per call.
ir::expr *lowerer::lower_unconstrained_call(const expr &e, const function_decl &f)
{
    if (e.args.size() != f.params.size()) {
        report(e.line, e.column,
               std::format("'{}' takes {} argument(s), but this call has {}", f.name,
                           f.params.size(), e.args.size()));
        return placeholder();
    }
    std::vector<std::size_t> param_indices;
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        if (is_vector_family_type_name(to_lower(f.params[i].type.name)) &&
            !f.params[i].type.has_constant_range) {
            param_indices.push_back(i);
        }
    }
    int width = 0;
    for (std::size_t i = 0; i < param_indices.size(); ++i) {
        std::size_t idx = param_indices[i];
        std::optional<operand_info> info = resolve_operand_info(*e.args[idx]);
        if (!info) {
            report(e.args[idx]->line, e.args[idx]->column,
                   std::format("'{}''s own unconstrained parameter's width must be known at "
                               "conversion time here (a plain signal/port or variable name, "
                               "optionally wrapped in unsigned(..)/signed(..)); general "
                               "expressions aren't supported yet",
                               f.name));
            return placeholder();
        }
        if (i == 0) {
            width = info->width;
        } else if (info->width != width) {
            // Every unconstrained parameter of one function is assumed
            // to share the same actual width at any one call (true for
            // every real case so far, e.g. 'sel_suv_f's own 't'/'f'):
            // real VHDL itself has no other sensible use for two
            // differently-sized ones in the same call anyway.
            report(e.line, e.column,
                   std::format("'{}''s own unconstrained parameters were called with "
                               "different widths ({} vs {}); not supported",
                               f.name, width, info->width));
            return placeholder();
        }
    }
    std::string mangled = std::format("{}_{}", f.name, width);
    std::string lmangled = to_lower(mangled);
    if (!specialized_names_.contains(lmangled)) {
        if (specializing_names_.contains(lmangled)) {
            report(e.line, e.column,
                   std::format("'{}' cannot call itself (recursion isn't supported)", f.name));
            return placeholder();
        }
        specializing_names_.insert(lmangled);
        lower_function_specialization(f, param_indices, width, mangled);
        specializing_names_.erase(lmangled);
        specialized_names_.insert(lmangled);
    }
    std::vector<ir::expr *> args;
    args.reserve(e.args.size());
    for (expr *arg : e.args) {
        args.push_back(lower_expr(*arg));
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::call;
    node->text = arena_string(mangled);
    node->args = hb::common::make_array<ir::expr *>(arena_, args);
    return node;
}

// Lowers one concrete-width specialization of an unconstrained
// function (see lower_unconstrained_call above), mirroring
// lower_function_decl's own structure exactly except: the unconstrained
// parameter's own type is built directly from `width` instead of
// through lower_subtype, an unconstrained return type is resolved the
// same way, and unconstrained_param_width_ is set for the body's own
// duration so an attribute on that parameter ('length/'low/'high, or a
// for loop's own '<name>'range) resolves against it too.
void lowerer::lower_function_specialization(const function_decl &f,
                                            const std::vector<std::size_t> &param_indices,
                                            int width, const std::string &mangled_name)
{
    struct scope_guard {
        lowerer *self;
        std::vector<std::string> names;
        ~scope_guard()
        {
            for (const std::string &n : names) {
                self->symbols_.erase(n);
                self->variable_names_.erase(n);
                self->declared_names_.erase(n);
            }
        }
    } guard{this, {}};

    std::optional<std::pair<std::vector<std::string>, int>> previous_width =
        unconstrained_param_width_;

    bool ok = true;
    std::vector<ir::param> params;
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        const param_decl &p = f.params[i];
        bool is_unconstrained =
            std::find(param_indices.begin(), param_indices.end(), i) != param_indices.end();
        std::optional<ir::type> t;
        if (is_unconstrained) {
            bool is_signed_type = to_lower(p.type.name) == "signed";
            t = ir::type{width, is_signed_type, {}, 0, {}, {}};
        } else {
            t = lower_subtype(p.type);
        }
        if (!t) {
            ok = false;
            continue;
        }
        if (!declare_unique(p.name, p.type.line, p.type.column, "function parameter")) {
            ok = false;
            continue;
        }
        declare(p.name, *t);
        std::string plname = to_lower(p.name);
        variable_names_.insert(plname);
        guard.names.push_back(plname);
        params.push_back(ir::param{p.name, *t});
    }

    std::vector<std::string> unconstrained_lnames;
    for (std::size_t idx : param_indices) {
        unconstrained_lnames.push_back(to_lower(f.params[idx].name));
    }
    unconstrained_param_width_ = std::make_pair(unconstrained_lnames, width);

    std::optional<ir::type> return_type;
    if (is_vector_family_type_name(to_lower(f.return_type.name)) &&
        !f.return_type.has_constant_range) {
        bool is_signed_type = to_lower(f.return_type.name) == "signed";
        return_type = ir::type{width, is_signed_type, {}, 0, {}, {}};
    } else {
        return_type = lower_subtype(f.return_type);
    }
    if (!return_type) {
        ok = false;
    }

    std::vector<ir::signal> locals;
    for (const variable_decl &v : f.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!declare_unique(v.name, v.type.line, v.type.column, "function-local variable")) {
            continue;
        }
        declare(v.name, *t);
        std::string vlname = to_lower(v.name);
        variable_names_.insert(vlname);
        guard.names.push_back(vlname);
        locals.push_back(ir::signal{v.name, *t, {}});
    }

    std::optional<ir::type> previous_return_type = current_return_type_;
    current_return_type_ = return_type;
    std::vector<ir::stmt *> body = lower_stmts(f.body);
    current_return_type_ = previous_return_type;
    unconstrained_param_width_ = previous_width;
    if (!ok) {
        return;
    }

    ir::function fn;
    fn.name = arena_string(mangled_name);
    fn.params = hb::common::make_array<ir::param>(arena_, params);
    fn.return_type = *return_type;
    fn.locals = hb::common::make_array<ir::signal>(arena_, locals);
    fn.body = hb::common::make_array<ir::stmt *>(arena_, body);
    specializations_.push_back(fn);
}

std::vector<ir::stmt *> lowerer::lower_stmts(std::span<stmt *> in)
{
    std::vector<ir::stmt *> out;
    out.reserve(in.size());
    for (stmt *s : in) {
        if (s->kind == stmt_kind::assert_stmt && options_.drop_asserts) {
            continue; // '--opt assert=drop': omit it, not even as a no-op placeholder
        }
        if (s->kind == stmt_kind::for_loop) {
            lower_for_loop_stmt(*s, out);
            continue;
        }
        out.push_back(lower_stmt(*s));
    }
    return out;
}

// Recognizes the clock-edge idioms this milestone supports: rising_edge
// or falling_edge calls, and the equivalent "clk'event and clk = '1'"
// (or '0') form. Anything else returns nullopt, meaning "not a clock
// edge" rather than "malformed" -- the caller treats that as ordinary
// combinational logic.
std::optional<std::pair<std::string_view, ir::clock_edge>>
lowerer::recognize_clock_edge(const expr &cond)
{
    if (cond.kind == expr_kind::call) {
        std::string lcallee = to_lower(cond.callee);
        bool rising = lcallee == "rising_edge";
        if ((rising || lcallee == "falling_edge") && cond.args.size() == 1 &&
            cond.args[0]->kind == expr_kind::name) {
            return std::make_pair(cond.args[0]->text,
                                  rising ? ir::clock_edge::pos : ir::clock_edge::neg);
        }
        return std::nullopt;
    }
    if (cond.kind == expr_kind::binary && cond.bop == binary_op::logical_and &&
        cond.a->kind == expr_kind::attribute && to_lower(cond.a->callee) == "event" &&
        cond.b->kind == expr_kind::binary && cond.b->bop == binary_op::eq &&
        cond.b->a->kind == expr_kind::name && to_lower(cond.b->a->text) == to_lower(cond.a->text) &&
        cond.b->b->kind == expr_kind::bit_literal) {
        if (cond.b->b->text == "'1'") {
            return std::make_pair(cond.a->text, ir::clock_edge::pos);
        }
        if (cond.b->b->text == "'0'") {
            return std::make_pair(cond.a->text, ir::clock_edge::neg);
        }
    }
    return std::nullopt;
}

void lowerer::collect_assigned_names(std::span<stmt *> body, std::unordered_set<std::string> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::assign:
            if (!s->is_variable) {
                out.insert(to_lower(s->target));
            }
            break;
        case stmt_kind::if_stmt:
            for (const if_branch &b : s->branches) {
                collect_assigned_names(b.body, out);
            }
            break;
        case stmt_kind::case_stmt:
            for (const case_choice &c : s->cases) {
                collect_assigned_names(c.body, out);
            }
            break;
        case stmt_kind::for_loop:
            collect_assigned_names(s->body, out);
            break;
        case stmt_kind::wait_until:
        case stmt_kind::assert_stmt:
        case stmt_kind::return_stmt:
            break;
        }
    }
}

void lowerer::collect_signal_assign_sites(std::span<stmt *> body,
                                          std::vector<std::tuple<std::string_view, int, int>> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::assign:
            // A record field/array element target is excluded: two
            // writers of different fields/elements are independent
            // drivers, not one signal driven twice.
            if (!s->is_variable && s->field.empty() && !s->index) {
                out.emplace_back(s->target, s->line, s->column);
            }
            break;
        case stmt_kind::if_stmt:
            for (const if_branch &b : s->branches) {
                collect_signal_assign_sites(b.body, out);
            }
            break;
        case stmt_kind::case_stmt:
            for (const case_choice &c : s->cases) {
                collect_signal_assign_sites(c.body, out);
            }
            break;
        case stmt_kind::for_loop:
            collect_signal_assign_sites(s->body, out);
            break;
        case stmt_kind::wait_until:
        case stmt_kind::assert_stmt:
        case stmt_kind::return_stmt:
            break;
        }
    }
}

void lowerer::note_driver_site(std::string_view target, int line, int column)
{
    // Deduped by (line, column): an unrolled for-generate re-lowers the
    // same source statement once per iteration, same location each
    // time, which is really one driver construct, not N of them.
    std::vector<std::pair<int, int>> &sites = driver_sites_[to_lower(target)];
    std::pair<int, int> site{line, column};
    if (std::find(sites.begin(), sites.end(), site) == sites.end()) {
        sites.push_back(site);
    }
}

void lowerer::collect_read_names(const expr &e, std::unordered_set<std::string> &out)
{
    switch (e.kind) {
    case expr_kind::name:
        out.insert(to_lower(e.text));
        break;
    case expr_kind::bit_literal:
    case expr_kind::int_literal:
    case expr_kind::vector_literal:
        break;
    case expr_kind::others_fill:
    case expr_kind::unary:
        collect_read_names(*e.a, out);
        break;
    case expr_kind::binary:
        collect_read_names(*e.a, out);
        collect_read_names(*e.b, out);
        break;
    case expr_kind::call: {
        // A call-shaped array read, 'mem(addr)' (see lower_expr's own
        // array check): the array itself is read too, not just its
        // index argument.
        const ir::type *array_type = lookup(e.callee);
        if (array_type && array_type->array_depth > 0) {
            out.insert(to_lower(e.callee));
        }
        for (expr *arg : e.args) {
            collect_read_names(*arg, out);
        }
        break;
    }
    case expr_kind::attribute:
        out.insert(to_lower(e.text));
        break;
    case expr_kind::cond:
        collect_read_names(*e.a, out);
        collect_read_names(*e.b, out);
        if (e.c) {
            collect_read_names(*e.c, out);
        }
        break;
    case expr_kind::field:
        collect_read_names(*e.a, out); // e.a is the base record's own plain-name expr
        break;
    case expr_kind::array_aggregate:
        // Never actually reachable from a process body statement (only
        // ever built for a signal's own declarative ':=' default, which
        // this function's caller never walks into); here only so the
        // switch stays exhaustive.
        break;
    case expr_kind::record_aggregate:
        for (const expr *v : e.args) {
            collect_read_names(*v, out);
        }
        break;
    case expr_kind::slice_read:
        // The base name itself is read; the bound expressions ('b'/'c')
        // are always compile-time constants once lowered (see
        // lower_slice_read), never a real signal read.
        out.insert(to_lower(e.a->text));
        break;
    }
}

void lowerer::collect_read_names(std::span<stmt *> body, std::unordered_set<std::string> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::assign:
            if (s->index) {
                collect_read_names(*s->index, out);
            }
            collect_read_names(*s->value, out);
            break;
        case stmt_kind::if_stmt:
            for (const if_branch &b : s->branches) {
                if (b.condition) {
                    collect_read_names(*b.condition, out);
                }
                collect_read_names(b.body, out);
            }
            break;
        case stmt_kind::case_stmt:
            collect_read_names(*s->selector, out);
            for (const case_choice &c : s->cases) {
                for (expr *v : c.values) {
                    collect_read_names(*v, out);
                }
                collect_read_names(c.body, out);
            }
            break;
        case stmt_kind::wait_until:
        case stmt_kind::assert_stmt:
            collect_read_names(*s->value, out);
            break;
        case stmt_kind::return_stmt:
            if (s->value) {
                collect_read_names(*s->value, out);
            }
            break;
        case stmt_kind::for_loop:
            // The loop variable itself is never a read of a signal/port
            // (it folds to a literal at lowering time, see loop_vars_),
            // so only the body's own reads matter here.
            collect_read_names(s->body, out);
            break;
        }
    }
}

// A combinational process must use blocking assignment in SV (always_ff
// with non-blocking '<=' is what naturally gives a clocked process's
// reads the deferred-update semantics VHDL signals have; always_comb's
// blocking '=' does not). That makes reading a signal after writing it
// earlier in the very same combinational process a real hazard: VHDL
// still returns the signal's value from *before* this process invocation
// (9.5.1), but naive blocking assignment would return the value just
// written here, silently changing behavior.
//
// The fix (docs/PLAN.md `read-after-write` option, default `temp`): for
// every signal both written and read somewhere in this process, snapshot
// its value into a generated shadow signal as the very first statement
// (blocking, so the snapshot itself is visible immediately), then lower
// every read of that signal in this process body to read the shadow
// instead. The real signal is still the assignment target, so later
// processes and concurrent assignments see the correctly updated value;
// only this process's own reads are affected, exactly matching VHDL.
void lowerer::lower_comb_process(const process_stmt &p, ir::process &out, int process_index)
{
    out.kind = ir::process_kind::comb;

    std::unordered_set<std::string> writes;
    std::unordered_set<std::string> reads;
    collect_assigned_names(p.body, writes);
    collect_read_names(p.body, reads);

    std::vector<ir::stmt *> snapshots;
    raw_shadow_.clear();
    for (const std::string &lname : writes) {
        if (!reads.contains(lname) || variable_names_.contains(lname)) {
            continue;
        }
        const ir::type *t = lookup(lname);
        if (!t) {
            continue; // the assignment itself will report "undeclared"
        }
        std::string shadow_str = std::format("{}__rw{}", lname, process_index);
        if (!declare_unique(shadow_str, 0, 0, "generated shadow signal")) {
            continue; // a name this unlikely to collide isn't worth failing the build over
        }
        std::string_view shadow = arena_string(shadow_str);
        signals_.push_back(ir::signal{shadow, *t, {}});
        raw_shadow_[lname] = shadow;

        auto *orig = arena_.make<ir::expr>();
        orig->kind = ir::expr_kind::name;
        orig->text = spelling_[lname];

        auto *snap = arena_.make<ir::stmt>();
        snap->kind = ir::stmt_kind::assign;
        snap->is_variable = true; // blocking: the snapshot must take effect immediately
        snap->target = shadow;
        snap->value = orig;
        snapshots.push_back(snap);
    }

    std::vector<ir::stmt *> body = lower_stmts(p.body);
    raw_shadow_.clear();

    snapshots.insert(snapshots.end(), body.begin(), body.end());
    out.body = hb::common::make_array<ir::stmt *>(arena_, snapshots);
}

bool lowerer::lower_process(const process_stmt &p, ir::process &out, int process_index)
{
    // Unscopes process-local variables (and their symbol-table entries)
    // on every exit path, however this function returns.
    struct variable_scope {
        lowerer *self;
        std::vector<std::string> names;
        ~variable_scope()
        {
            for (const std::string &n : names) {
                self->symbols_.erase(n);
                self->variable_names_.erase(n);
            }
        }
    } scope{this, {}};

    for (const variable_decl &v : p.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!declare_unique(v.name, v.type.line, v.type.column, "variable")) {
            continue;
        }
        declare(v.name, *t);
        std::string lname = to_lower(v.name);
        variable_names_.insert(lname);
        scope.names.push_back(lname);
        signals_.push_back(ir::signal{v.name, *t, {}});
    }

    if (p.sensitivity.size() == 1 && p.sensitivity[0] != "all" && p.body.size() == 1 &&
        p.body[0]->kind == stmt_kind::if_stmt) {
        const stmt &top = *p.body[0];
        for (std::size_t i = 0; i < top.branches.size(); ++i) {
            const if_branch &b = top.branches[i];
            if (!b.condition) {
                continue; // a trailing 'else' is never the clock-edge condition
            }
            auto clk = recognize_clock_edge(*b.condition);
            if (!clk) {
                continue;
            }
            if (i != top.branches.size() - 1) {
                report(b.condition->line, b.condition->column,
                       "the clock-edge condition must be the final branch checked (e.g. 'if "
                       "reset then .. elsif rising_edge(clk) then ..')");
                return false;
            }
            if (to_lower(clk->first) != to_lower(p.sensitivity[0])) {
                report(b.condition->line, b.condition->column,
                       std::format("process is sensitive to '{}' but the clock-edge condition "
                                   "uses '{}'",
                                   p.sensitivity[0], clk->first));
                return false;
            }
            out.kind = ir::process_kind::ff;
            out.clock = clk->first;
            out.edge = clk->second;
            if (i == 0) {
                out.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
                return true;
            }
            std::vector<ir::if_branch> branches;
            for (std::size_t j = 0; j < i; ++j) {
                ir::if_branch ib;
                ib.condition = lower_expr(*top.branches[j].condition);
                ib.body =
                    hb::common::make_array<ir::stmt *>(arena_, lower_stmts(top.branches[j].body));
                branches.push_back(ib);
            }
            ir::if_branch else_branch; // the clock branch becomes the implicit 'else'
            else_branch.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
            branches.push_back(else_branch);

            auto *wrapper = arena_.make<ir::stmt>();
            wrapper->kind = ir::stmt_kind::if_stmt;
            wrapper->branches = hb::common::make_array<ir::if_branch>(arena_, branches);
            std::vector<ir::stmt *> body{wrapper};
            out.body = hb::common::make_array<ir::stmt *>(arena_, body);
            return true;
        }
    }

    // The 'wait until <clock edge>' idiom: a process with no sensitivity
    // list whose first (and here, only recognized) statement is a wait.
    // Everything after it is the clocked body, same as the sensitivity-
    // list form above, minus the clock check itself (the wait already
    // is it).
    if (p.sensitivity.empty() && !p.body.empty() && p.body[0]->kind == stmt_kind::wait_until) {
        auto clk = recognize_clock_edge(*p.body[0]->value);
        if (!clk) {
            report(p.body[0]->line, p.body[0]->column,
                   "'wait until' needs a recognized clock-edge condition (rising_edge(..), "
                   "falling_edge(..) or 'event)");
            return false;
        }
        out.kind = ir::process_kind::ff;
        out.clock = clk->first;
        out.edge = clk->second;
        out.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(p.body.subspan(1)));
        return true;
    }

    lower_comb_process(p, out, process_index);
    return true;
}

// Resolves and lowers one instance's generic or port map against the
// instantiated entity's own declared names (`decl_names`, in
// declaration order: a positional item consumes the next one each
// time). Reports (and keeps going past) an unknown formal name, a name
// connected more than once, a positional item past the last declared
// name, and -- when `require_all` (ports; never generics, which may
// freely fall back to their own default) -- any declared name never
// covered at all. Returns false if anything was wrong, in which case
// `out` should not be trusted as complete.
bool lowerer::lower_association_list(std::span<association_item> items,
                                     const std::vector<std::string_view> &decl_names,
                                     bool is_generic, bool require_all,
                                     std::string_view entity_name, int line, int column,
                                     std::vector<ir::connection> &out)
{
    const char *what = is_generic ? "generic" : "port";
    std::unordered_set<std::string> seen; // lowercase declared name
    std::size_t next_positional = 0;
    bool ok = true;
    for (const association_item &item : items) {
        std::string_view decl_name;
        if (!item.formal_name.empty()) {
            std::string lformal = to_lower(item.formal_name);
            bool found = false;
            for (std::string_view n : decl_names) {
                if (to_lower(n) == lformal) {
                    decl_name = n;
                    found = true;
                    break;
                }
            }
            if (!found) {
                report(item.line, item.column,
                       std::format("entity '{}' has no {} named '{}'", entity_name, what,
                                   item.formal_name));
                ok = false;
                continue;
            }
        } else {
            if (next_positional >= decl_names.size()) {
                report(item.line, item.column,
                       std::format("entity '{}' only has {} {}(s); this is one too many",
                                   entity_name, decl_names.size(), what));
                ok = false;
                continue;
            }
            decl_name = decl_names[next_positional];
            ++next_positional;
        }
        if (!seen.insert(to_lower(decl_name)).second) {
            report(item.line, item.column,
                   std::format("{} '{}' of entity '{}' is connected more than once", what,
                               decl_name, entity_name));
            ok = false;
            continue;
        }
        if (item.is_open && is_generic) {
            report(item.line, item.column, "'open' is not meaningful in a generic map");
            ok = false;
            continue;
        }
        ir::expr *actual = item.is_open ? nullptr : lower_expr(*item.actual);
        out.push_back(ir::connection{decl_name, actual});
    }
    if (require_all) {
        for (std::string_view name : decl_names) {
            if (!seen.contains(to_lower(name))) {
                report(line, column,
                       std::format("port '{}' of entity '{}' is not connected (give it a "
                                   "signal, or 'open' if that is intended)",
                                   name, entity_name));
                ok = false;
            }
        }
    }
    return ok;
}

// A component's own declared name has to go in an unordered_map (for
// lookup elsewhere, e.g. default-binding resolution); every empty-
// association-list use of entity_signature's own two fields on an
// *entity*'s behalf already goes through entities_, built once up
// front (build_entity_registry) -- a component_decl, being purely
// architecture-local, has no equivalent single build step, so
// lower_component_decl below builds one entry at a time instead.
void lowerer::lower_component_decl(const component_decl &c)
{
    std::string lname = to_lower(c.name);
    if (components_.contains(lname)) {
        report(c.line, c.column, std::format("component '{}' is declared more than once", c.name));
        return;
    }
    entity_signature sig;
    for (const generic_decl &g : c.generics) {
        sig.generic_names.push_back(g.name);
    }
    for (const port_decl &p : c.ports) {
        sig.port_names.push_back(p.name);
    }
    components_[lname] = std::move(sig);
}

std::optional<ir::function> lowerer::lower_function_decl(const function_decl &f)
{
    std::string lname = to_lower(f.name);
    if (functions_.contains(lname) || components_.contains(lname) || entities_.contains(lname) ||
        unconstrained_functions_.contains(lname)) {
        report(f.line, f.column, std::format("'{}' is declared more than once", f.name));
        return std::nullopt;
    }

    // A genuinely unconstrained vector parameter (no range at all, e.g.
    // NEORV32's own 'or_reduce_f(d : std_ulogic_vector)') is never
    // lowered here: there is no single SV function signature for a
    // real VHDL subprogram whose own width varies by the actual
    // argument at each call site. Deferred instead, as the raw
    // declaration, to lower_function_specialization, called lazily
    // from each call site once its own argument's width is known.
    bool has_unconstrained_param = false;
    for (const param_decl &p : f.params) {
        if (is_vector_family_type_name(to_lower(p.type.name)) && !p.type.has_constant_range) {
            has_unconstrained_param = true;
            break;
        }
    }
    if (has_unconstrained_param) {
        unconstrained_functions_[lname] = &f;
        return std::nullopt;
    }

    // A function's own parameters and local variables are scoped to it
    // alone, never hoisted to the module the way a process-local
    // variable's own are (see ir::function's own doc comment) -- every
    // name declared below is unscoped again on every exit path, however
    // this function returns, by this RAII guard. Unlike
    // lower_process's own equivalent guard, this one also erases from
    // declared_names_: that set exists to keep every *module-scope*
    // name permanently unique (ports, signals, and process-locals,
    // which really are hoisted to module scope -- see declare_unique's
    // own doc comment), but a function's own params/locals never reach
    // module scope at all, so nothing outside this function could ever
    // collide with them regardless of their own names; without this,
    // a function parameter could never again share a name with
    // anything declared *later* in the same architecture (e.g. a port
    // of the same common name, 'a'/'b'/...), a real bug this fixes.
    struct scope_guard {
        lowerer *self;
        std::vector<std::string> names;
        ~scope_guard()
        {
            for (const std::string &n : names) {
                self->symbols_.erase(n);
                self->variable_names_.erase(n);
                self->declared_names_.erase(n);
            }
        }
    } guard{this, {}};

    bool ok = true;
    std::vector<ir::param> params;
    for (const param_decl &p : f.params) {
        std::optional<ir::type> t = lower_subtype(p.type);
        if (!t) {
            ok = false;
            continue;
        }
        if (!declare_unique(p.name, p.type.line, p.type.column, "function parameter")) {
            ok = false;
            continue;
        }
        declare(p.name, *t);
        std::string plname = to_lower(p.name);
        variable_names_.insert(plname);
        guard.names.push_back(plname);
        params.push_back(ir::param{p.name, *t});
    }

    std::optional<ir::type> return_type = lower_subtype(f.return_type);
    if (!return_type) {
        ok = false;
    }

    std::vector<ir::signal> locals;
    for (const variable_decl &v : f.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!declare_unique(v.name, v.type.line, v.type.column, "function-local variable")) {
            continue;
        }
        declare(v.name, *t);
        std::string vlname = to_lower(v.name);
        variable_names_.insert(vlname);
        guard.names.push_back(vlname);
        locals.push_back(ir::signal{v.name, *t, {}});
    }

    std::optional<ir::type> previous_return_type = current_return_type_;
    current_return_type_ = return_type;
    std::vector<ir::stmt *> body = lower_stmts(f.body);
    current_return_type_ = previous_return_type;
    if (!ok) {
        return std::nullopt;
    }

    ir::function fn;
    fn.name = f.name;
    fn.params = hb::common::make_array<ir::param>(arena_, params);
    fn.return_type = *return_type;
    fn.locals = hb::common::make_array<ir::signal>(arena_, locals);
    fn.body = hb::common::make_array<ir::stmt *>(arena_, body);

    // Only registered now, after its own body already lowered: a
    // function calling itself (or one declared later calling one
    // declared earlier calling it back) isn't supported -- recursion
    // has no synthesis mapping this project would give it anyway -- so
    // such a call is simply not found, the same clear "unknown
    // function" error any other undeclared name gets.
    std::vector<ir::type> param_types;
    param_types.reserve(params.size());
    for (const ir::param &p : params) {
        param_types.push_back(p.kind);
    }
    functions_[lname] = function_info{f.name, f.params.size(), std::move(param_types)};
    return fn;
}

std::optional<ir::instance> lowerer::lower_instance(const instance_decl &inst)
{
    if (!declare_unique(inst.label, inst.line, inst.column, "instance")) {
        return std::nullopt;
    }
    const entity_signature *sig = nullptr;
    if (inst.is_component) {
        auto comp_it = components_.find(to_lower(inst.entity_name));
        if (comp_it == components_.end()) {
            report(inst.line, inst.column,
                   std::format("component '{}' is not declared in this architecture",
                               inst.entity_name));
            return std::nullopt;
        }
        sig = &comp_it->second;
        // Default binding (docs/CHECKLIST.md M4; no 'configuration'
        // support): the component's instantiations still need a real
        // entity of the exact same name to actually become an SV module
        // instantiation of.
        if (!entities_.contains(to_lower(inst.entity_name))) {
            report(inst.line, inst.column,
                   std::format("no entity named '{}' found for component '{}''s default "
                               "binding (a 'configuration' choosing a different one isn't "
                               "supported yet)",
                               inst.entity_name, inst.entity_name));
            return std::nullopt;
        }
    } else {
        auto entity_it = entities_.find(to_lower(inst.entity_name));
        if (entity_it == entities_.end()) {
            report(inst.line, inst.column,
                   std::format("instantiated entity '{}' is not declared in any input file",
                               inst.entity_name));
            return std::nullopt;
        }
        sig = &entity_it->second;
        if (!inst.architecture_name.empty()) {
            // An explicit 'entity_name(architecture_name)' selection has
            // to name a real architecture of this entity, and -- since
            // this project only ever converts one architecture per
            // entity, the last-declared one, everywhere else too (see
            // entity_signature's own doc comment) -- it has to be that
            // same last one, or it would silently disagree with the SV
            // module this entity actually becomes.
            if (sig->architecture_names.empty()) {
                report(inst.line, inst.column,
                       std::format("entity '{}' has no architecture declared, so '{}' can't "
                                   "be selected for it",
                                   inst.entity_name, inst.architecture_name));
                return std::nullopt;
            }
            std::string lwant = to_lower(inst.architecture_name);
            bool is_known = false;
            for (std::string_view name : sig->architecture_names) {
                if (to_lower(name) == lwant) {
                    is_known = true;
                    break;
                }
            }
            if (!is_known) {
                report(inst.line, inst.column,
                       std::format("entity '{}' has no architecture named '{}'", inst.entity_name,
                                   inst.architecture_name));
                return std::nullopt;
            }
            if (to_lower(sig->architecture_names.back()) != lwant) {
                report(inst.line, inst.column,
                       std::format("architecture '{}' can't be selected for entity '{}' here: "
                                   "only its last-declared architecture ('{}') is ever "
                                   "converted (this project's 'multi-arch: last' default, "
                                   "docs/PLAN.md section 5), so selecting any other one per "
                                   "instance isn't supported",
                                   inst.architecture_name, inst.entity_name,
                                   sig->architecture_names.back()));
                return std::nullopt;
            }
        }
    }

    std::vector<ir::connection> generics;
    bool generics_ok = lower_association_list(
        inst.generic_map, sig->generic_names, /*is_generic=*/true,
        /*require_all=*/false, inst.entity_name, inst.line, inst.column, generics);
    std::vector<ir::connection> ports;
    bool ports_ok = lower_association_list(inst.port_map, sig->port_names, /*is_generic=*/false,
                                           /*require_all=*/true, inst.entity_name, inst.line,
                                           inst.column, ports);
    if (!generics_ok || !ports_ok) {
        return std::nullopt;
    }

    ir::instance result;
    result.label = inst.label;
    result.module_name = inst.entity_name;
    result.generics = hb::common::make_array<ir::connection>(arena_, generics);
    result.ports = hb::common::make_array<ir::connection>(arena_, ports);
    return result;
}

ir::process lowerer::lower_concurrent_assert(const concurrent_assert &a)
{
    auto *node = arena_.make<ir::stmt>();
    node->kind = ir::stmt_kind::assert_stmt;
    node->value = lower_expr(*a.condition);
    node->assert_message =
        a.assert_has_message ? a.assert_message : std::string_view("Assertion violation.");
    node->assert_severity = map_severity_level(a.assert_severity);

    ir::process proc;
    proc.kind = ir::process_kind::comb;
    std::vector<ir::stmt *> body{node};
    proc.body = hb::common::make_array<ir::stmt *>(arena_, body);
    return proc;
}

ir::expr *lowerer::lower_constant_literal(const expr &e, std::string_view signal_name)
{
    if (e.kind != expr_kind::bit_literal && e.kind != expr_kind::vector_literal &&
        e.kind != expr_kind::int_literal) {
        report(e.line, e.column,
               std::format("'{}'s initial value elements must be literal values, not a general "
                           "expression",
                           signal_name));
        return nullptr;
    }
    return lower_expr(e);
}

void lowerer::lower_array_initial_value(const expr &default_value, const ir::type &t,
                                        std::string_view signal_name, std::vector<ir::expr *> &out)
{
    if (default_value.kind == expr_kind::others_fill) {
        ir::expr *fill = lower_constant_literal(*default_value.a, signal_name);
        if (!fill) {
            return;
        }
        for (int i = 0; i < t.array_depth; ++i) {
            out.push_back(fill);
        }
        return;
    }
    if (default_value.kind != expr_kind::array_aggregate) {
        report(default_value.line, default_value.column,
               std::format("'{}'s initial value must be a parenthesized list of literal element "
                           "values, '(v0, v1, ..)', or an '(others => ..)' fill",
                           signal_name));
        return;
    }
    if (static_cast<int>(default_value.args.size()) != t.array_depth) {
        report(default_value.line, default_value.column,
               std::format("'{}'s initial value has {} element(s), but its array type has {}",
                           signal_name, default_value.args.size(), t.array_depth));
        return;
    }
    for (expr *el : default_value.args) {
        ir::expr *v = lower_constant_literal(*el, signal_name);
        if (!v) {
            return; // lower_constant_literal already reported why
        }
        out.push_back(v);
    }
}

void lowerer::lower_block_contents(std::span<signal_decl> signal_decls,
                                   std::span<concurrent_assign> raw_assigns,
                                   std::span<process_stmt> raw_processes,
                                   std::span<instance_decl> raw_instances,
                                   std::span<concurrent_assert> raw_asserts,
                                   std::vector<ir::concurrent_assign> &assigns_out,
                                   std::vector<ir::process> &processes_out,
                                   std::vector<ir::instance> &instances_out, int &process_index)
{
    for (const signal_decl &s : signal_decls) {
        std::optional<ir::type> t = lower_subtype(s.type);
        if (!t) {
            continue;
        }
        if (!declare_unique(s.name, s.type.line, s.type.column, "signal")) {
            continue;
        }
        declare(s.name, *t);
        std::vector<ir::expr *> init_values;
        if (s.default_value && t->array_depth > 0 && !options_.drop_init_values) {
            lower_array_initial_value(*s.default_value, *t, s.name, init_values);
            if (!init_values.empty() && options_.asic_target) {
                diagnostics_.report(
                    hb::common::severity::warning,
                    {file_name_, s.default_value->line, s.default_value->column},
                    std::format("signal '{}' has an initial value; an ASIC target needs a "
                                "vendor memory macro for this (docs/PLAN.md section 6; "
                                "'--target fpga' keeps it as-is)",
                                s.name),
                    "INITVAL");
            }
        }
        // A scalar/vector signal's own default value (s.default_value
        // when t->array_depth == 0) is deliberately not handled here at
        // all -- a separate, pre-existing scope boundary (see
        // signal_decl's own doc comment), not something this bullet
        // changes. '--opt init-value=drop' (options_.drop_init_values)
        // skips this block entirely, so a dropped array never gets this
        // warning either -- there is no longer anything in the output to
        // warn about.
        signals_.push_back(
            ir::signal{s.name, *t, hb::common::make_array<ir::expr *>(arena_, init_values)});
    }
    for (const concurrent_assign &a : raw_assigns) {
        target_selector sel = lower_target_selector(a.target, a.index, a.field, a.line, a.column);
        // A whole-signal target's own type picks the right literal reading
        // for the value (see lower_expr_as), same as a sequential
        // assignment's target does.
        const ir::type *target_type = (!a.index && a.field.empty()) ? lookup(a.target) : nullptr;
        ir::expr *value =
            target_type ? lower_expr_as(*a.value, *target_type) : lower_expr(*a.value);
        assigns_out.push_back(ir::concurrent_assign{a.target, sel.index, sel.field, value});
        // Whole-signal assignments only -- see collect_signal_assign_sites's
        // own comment on why a record field or array element is excluded.
        if (a.field.empty() && !a.index) {
            note_driver_site(a.target, a.line, a.column);
        }
    }
    for (const process_stmt &p : raw_processes) {
        ir::process proc;
        if (lower_process(p, proc, process_index)) {
            processes_out.push_back(proc);
            std::vector<std::tuple<std::string_view, int, int>> driven;
            collect_signal_assign_sites(p.body, driven);
            std::unordered_set<std::string> seen_in_this_process;
            for (const auto &[name, line, column] : driven) {
                if (seen_in_this_process.insert(to_lower(name)).second) {
                    note_driver_site(name, line, column);
                }
            }
        }
        ++process_index;
    }
    for (const instance_decl &inst : raw_instances) {
        if (std::optional<ir::instance> lowered = lower_instance(inst)) {
            instances_out.push_back(*lowered);
        }
    }
    if (!options_.drop_asserts) {
        for (const concurrent_assert &a : raw_asserts) {
            processes_out.push_back(lower_concurrent_assert(a));
        }
    }
}

// Lowers one generate body's assigns/instances (never a process or a
// further nested block/generate: the parser already rejected those,
// see generate_body's own doc comment), prefixing every instance's own
// label with `label_prefix` so one unrolled-for-generate iteration's
// (or one if-generate's chosen branch's) instance labels can never
// collide with another's in the flat SV namespace an unrolled/
// specialized design ends up with -- see lower_for_generate and
// lower_if_generate, this function's only two callers.
void lowerer::lower_generate_body(const generate_body &body, std::string_view label_prefix,
                                  std::vector<ir::concurrent_assign> &assigns_out,
                                  std::vector<ir::instance> &instances_out)
{
    for (const concurrent_assign &a : body.assigns) {
        target_selector sel = lower_target_selector(a.target, a.index, a.field, a.line, a.column);
        assigns_out.push_back(
            ir::concurrent_assign{a.target, sel.index, sel.field, lower_expr(*a.value)});
        note_driver_site(a.target, a.line, a.column);
    }
    for (const instance_decl &inst : body.instances) {
        instance_decl renamed = inst;
        renamed.label = arena_string(std::format("{}_{}", label_prefix, inst.label));
        if (std::optional<ir::instance> lowered = lower_instance(renamed)) {
            instances_out.push_back(*lowered);
        }
    }
}

// Fully unrolls a for-generate (docs/CHECKLIST.md M4): its own range
// bound already has to resolve to concrete values the same way every
// other bound in this parser's grammar does (resolve_bound), so there
// is nothing a real SV 'generate for' would keep symbolic that this
// doesn't already know at conversion time. Each iteration's own loop-
// variable value is bound in loop_vars_ (restored to whatever it was
// before, so a nested reference from an enclosing for-generate -- not
// itself supported as *nesting*, but checked anyway for safety -- isn't
// permanently clobbered) just long enough to lower that one iteration's
// body; see lower_generate_body for the label-collision-avoiding prefix
// each iteration's own instances get.
void lowerer::lower_for_generate(const for_generate_decl &g,
                                 std::vector<ir::concurrent_assign> &assigns_out,
                                 std::vector<ir::instance> &instances_out)
{
    std::optional<int> first = resolve_generate_bound(g.first_bound_name, g.first_bound,
                                                      g.first_bound_line, g.first_bound_column);
    std::optional<int> second = resolve_generate_bound(g.second_bound_name, g.second_bound,
                                                       g.second_bound_line, g.second_bound_column);
    if (!first || !second) {
        return;
    }
    std::string lvar = to_lower(g.var_name);
    std::optional<long long> previous;
    auto previous_it = loop_vars_.find(lvar);
    if (previous_it != loop_vars_.end()) {
        previous = previous_it->second;
    }
    if (g.ascending) {
        for (int i = *first; i <= *second; ++i) {
            loop_vars_[lvar] = i;
            std::string prefix = std::format("{}_{}", g.label, i);
            lower_generate_body(g.body, prefix, assigns_out, instances_out);
        }
    } else {
        for (int i = *first; i >= *second; --i) {
            loop_vars_[lvar] = i;
            std::string prefix = std::format("{}_{}", g.label, i < 0 ? -i : i);
            lower_generate_body(g.body, prefix, assigns_out, instances_out);
        }
    }
    if (previous) {
        loop_vars_[lvar] = *previous;
    } else {
        loop_vars_.erase(lvar);
    }
}

// Selects exactly one branch of an if-generate statement (the first
// whose condition folds true, or the final 'else' if every condition
// folds false, or none at all if there is no 'else' either -- matching
// real VHDL's own elaboration-time choice exactly) and lowers only that
// one, at conversion time, from whatever constants/generics are already
// known (fold_scope below) -- there is no way to keep an entire
// alternative circuit symbolic the way a plain generic-dependent width
// can (ir::type::width_expr), so unlike that case, this one really does
// specialize, never keep.
void lowerer::lower_if_generate(const if_generate_decl &g,
                                std::vector<ir::concurrent_assign> &assigns_out,
                                std::vector<ir::instance> &instances_out)
{
    constant_table fold_scope = constants_;
    for (const auto &[name, info] : generics_) {
        fold_scope[name] = info.value;
    }
    for (const auto &[name, value] : loop_vars_) {
        fold_scope[name] = value;
    }
    for (const if_generate_branch &branch : g.branches) {
        if (branch.condition) {
            std::optional<long long> value = fold_const_expr(*branch.condition, fold_scope);
            if (!value) {
                report(branch.condition->line, branch.condition->column,
                       "an if-generate condition must fold, at conversion time, to a "
                       "comparison (=, /=, <, <=, >, >=) between literals, constants, "
                       "generics and loop variables; general boolean expressions aren't "
                       "supported yet");
                return;
            }
            if (*value == 0) {
                continue;
            }
        }
        lower_generate_body(branch.body, g.label, assigns_out, instances_out);
        return;
    }
}

ir::module *lowerer::run(const entity_decl &entity, const architecture_decl &architecture)
{
    // Generics first: a type, port or signal declared below may size
    // itself from one (resolve_vector_width), so generics_ has to be
    // populated before anything else is lowered. `fold_scope` starts as
    // a copy of the package constants visible here and gains each
    // generic as it folds, so a later generic's default may reference
    // an earlier one (real VHDL allows this), same as package constants
    // already allow among themselves (fold_package_constants).
    constant_table fold_scope = constants_;
    std::vector<ir::generic> generics_out;
    for (const generic_decl &g : entity.generics) {
        std::string ltype = to_lower(g.type.name);
        bool is_boolean_generic = ltype == "boolean";
        if (ltype != "integer" && ltype != "natural" && ltype != "positive" &&
            !is_boolean_generic) {
            report(g.line, g.column,
                   std::format("generic '{}' has type '{}', but only integer, natural, "
                               "positive and boolean generics are supported yet",
                               g.name, g.type.name));
            continue;
        }
        if (!g.default_value) {
            report(g.line, g.column,
                   std::format("generic '{}' needs a default value: a generic with none would "
                               "need every instantiation to supply it, which isn't checked yet",
                               g.name));
            continue;
        }
        std::optional<long long> folded = fold_const_expr(*g.default_value, fold_scope);
        if (!folded) {
            report(g.line, g.column,
                   std::format("generic '{}''s default value must be a literal, another "
                               "already-declared constant or generic, or +, -, *, / between "
                               "them (this is not general constant folding)",
                               g.name));
            continue;
        }
        if (!declare_unique(g.name, g.line, g.column, "generic")) {
            continue;
        }
        std::string lname = to_lower(g.name);
        generics_[lname] = generic_info{g.name, *folded};
        fold_scope[lname] = *folded;
        generics_out.push_back(
            ir::generic{g.name, arena_string(std::to_string(*folded)), is_boolean_generic});
    }

    // A used package's own types and functions (docs/CHECKLIST.md M4's
    // "NEORV32 whole core") are lowered first, as if declared locally,
    // through the exact same lower_type_decl/lower_function_decl the
    // architecture's own types/functions use right below.
    for (const type_decl &t : visible_types_) {
        lower_type_decl(t);
    }
    std::vector<ir::function> functions_out;
    for (const function_decl &f : visible_functions_) {
        if (std::optional<ir::function> fn = lower_function_decl(f)) {
            functions_out.push_back(*fn);
        }
    }
    for (const component_decl &c : visible_components_) {
        lower_component_decl(c);
    }

    for (const type_decl &t : architecture.types) {
        lower_type_decl(t);
    }
    for (const component_decl &c : architecture.components) {
        lower_component_decl(c);
    }
    for (const function_decl &f : architecture.functions) {
        if (std::optional<ir::function> fn = lower_function_decl(f)) {
            functions_out.push_back(*fn);
        }
    }

    std::vector<ir::port> ports;
    for (const port_decl &p : entity.ports) {
        std::optional<ir::type> t = lower_subtype(p.type);
        ir::port_dir dir = ir::port_dir::input;
        bool mode_ok = true;
        switch (p.mode) {
        case port_mode::in_mode:
            dir = ir::port_dir::input;
            break;
        case port_mode::out_mode:
            dir = ir::port_dir::output;
            break;
        case port_mode::inout_mode:
            dir = ir::port_dir::inout;
            break;
        case port_mode::buffer_mode:
        case port_mode::linkage_mode:
            report(p.type.line, p.type.column,
                   "'buffer' and 'linkage' ports are not supported until later milestones");
            mode_ok = false;
            break;
        }
        if (t && !t->enum_type_name.empty()) {
            report(p.type.line, p.type.column,
                   std::format("port '{}' can't have an enumeration type: its 'typedef enum' "
                               "is declared locally inside this module, not shared through a "
                               "package, so an instantiating module couldn't name the same "
                               "type for its own actual (packages only support 'constant' "
                               "declarations so far, not types)",
                               p.name));
            continue;
        }
        if (t && !t->record_type_name.empty()) {
            report(p.type.line, p.type.column,
                   std::format("port '{}' can't have a record type: its 'typedef struct' is "
                               "declared locally inside this module, not shared through a "
                               "package, so an instantiating module couldn't name the same "
                               "type for its own actual (packages only support 'constant' "
                               "declarations so far, not types)",
                               p.name));
            continue;
        }
        if (t && (t->is_string || t->is_char)) {
            report(p.type.line, p.type.column,
                   std::format("port '{}' can't have VHDL's 'string' or 'character' type: these "
                               "exist only to build 'report'/'assert' message text, with no "
                               "synthesizable hardware meaning as a port",
                               p.name));
            continue;
        }
        if (!t || !mode_ok) {
            continue;
        }
        if (!declare_unique(p.name, p.type.line, p.type.column, "port")) {
            continue;
        }
        declare(p.name, *t);
        ports.push_back(ir::port{p.name, dir, *t});
    }

    // A shared variable is declared storage, exactly like a signal (see
    // ir::signal's own doc comment) -- the only difference real VHDL
    // gives it is *assignment* semantics, which the front-end-agnostic
    // statement grammar already resolves purely from whether the source
    // wrote ':=' or '<=' (stmt::is_variable), needing no help here.
    // Marking its name into variable_names_ -- and, unlike a process-
    // local variable's own entry there, never unmarking it -- exempts
    // every read of it, in every process, from the read-after-write
    // shadowing a signal gets (lower_comb_process checks this same set),
    // matching real VHDL: a variable's read always sees the latest
    // write immediately, never a deferred, pre-process value.
    for (const shared_variable_decl &v : architecture.shared_variables) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!declare_unique(v.name, v.type.line, v.type.column, "shared variable")) {
            continue;
        }
        declare(v.name, *t);
        variable_names_.insert(to_lower(v.name));
        std::vector<ir::expr *> init_values;
        if (v.default_value && t->array_depth > 0 && !options_.drop_init_values) {
            lower_array_initial_value(*v.default_value, *t, v.name, init_values);
            if (!init_values.empty() && options_.asic_target) {
                diagnostics_.report(
                    hb::common::severity::warning,
                    {file_name_, v.default_value->line, v.default_value->column},
                    std::format("shared variable '{}' has an initial value; an ASIC target "
                                "needs a vendor memory macro for this (docs/PLAN.md section "
                                "6; '--target fpga' keeps it as-is)",
                                v.name),
                    "INITVAL");
            }
        }
        signals_.push_back(
            ir::signal{v.name, *t, hb::common::make_array<ir::expr *>(arena_, init_values)});
    }

    std::vector<ir::concurrent_assign> assigns;
    std::vector<ir::process> processes;
    std::vector<ir::instance> instances;
    int process_index = 0;
    lower_block_contents(architecture.signals, architecture.assigns, architecture.processes,
                         architecture.instances, architecture.asserts, assigns, processes,
                         instances, process_index);
    // Every block statement is transparent (block_decl's own doc
    // comment): its own types are lowered right here, in source order,
    // same as the architecture's own already were above, and everything
    // else it declares joins the architecture's own flat lists directly
    // -- there is no separate scope left to preserve in the output.
    std::vector<type_decl> all_types(visible_types_.begin(), visible_types_.end());
    all_types.insert(all_types.end(), architecture.types.begin(), architecture.types.end());
    for (const block_decl &b : architecture.blocks) {
        for (const type_decl &t : b.types) {
            lower_type_decl(t);
        }
        all_types.insert(all_types.end(), b.types.begin(), b.types.end());
        lower_block_contents(b.signals, b.assigns, b.processes, b.instances, b.asserts, assigns,
                             processes, instances, process_index);
    }
    for (const for_generate_decl &g : architecture.for_generates) {
        lower_for_generate(g, assigns, instances);
    }
    for (const if_generate_decl &g : architecture.if_generates) {
        lower_if_generate(g, assigns, instances);
    }

    // Checked once, module-wide. declared_names_ filters out a
    // typo'd/undeclared target (already its own error). Sorted since
    // an unordered_map's own order isn't deterministic.
    struct multi_driver_violation {
        std::string_view display_name;
        std::size_t count;
        int first_line;
        int second_line;
        int second_column;
    };
    std::vector<multi_driver_violation> violations;
    for (const auto &[lname, sites] : driver_sites_) {
        if (sites.size() > 1 && declared_names_.contains(lname)) {
            std::string_view display_name = lname;
            if (auto it = spelling_.find(lname); it != spelling_.end()) {
                display_name = it->second;
            }
            violations.push_back(
                {display_name, sites.size(), sites[0].first, sites[1].first, sites[1].second});
        }
    }
    std::sort(violations.begin(), violations.end(), [](const auto &a, const auto &b) {
        return std::tie(a.second_line, a.second_column) < std::tie(b.second_line, b.second_column);
    });
    for (const multi_driver_violation &v : violations) {
        report(v.second_line, v.second_column,
               std::format("'{}' has {} drivers (a concurrent assignment or a process each "
                           "count as one, however many statements inside write to it); real "
                           "hardware allows exactly one, with no resolution function supported "
                           "here -- the first driver is at line {}",
                           v.display_name, v.count, v.first_line));
    }

    if (!ok_) {
        return nullptr;
    }

    // Rebuilt from all_types rather than iterated out of enum_types_
    // directly, since that map's order isn't declaration order and
    // output has to be deterministic (docs/PLAN.md section 1: "same
    // input and options give byte-identical output").
    std::vector<ir::enum_type> enum_types_out;
    for (const type_decl &t : all_types) {
        auto it = enum_types_.find(to_lower(t.name));
        if (it == enum_types_.end()) {
            continue; // lower_type_decl already reported why (empty or a name collision)
        }
        enum_types_out.push_back(ir::enum_type{
            it->second.name, it->second.width,
            hb::common::make_array<std::string_view>(arena_, it->second.literal_spellings)});
    }

    std::vector<ir::record_type> record_types_out;
    for (const type_decl &t : all_types) {
        auto it = record_types_.find(to_lower(t.name));
        if (it == record_types_.end()) {
            continue; // lower_type_decl already reported why (empty or a name collision)
        }
        std::vector<ir::record_field> fields;
        for (const auto &[field_lname, field_name, field_type] : it->second.fields) {
            fields.push_back(ir::record_field{field_name, field_type});
        }
        record_types_out.push_back(ir::record_type{
            it->second.name, hb::common::make_array<ir::record_field>(arena_, fields)});
    }

    auto *out = arena_.make<ir::module>();
    out->name = entity.name;
    out->generics = hb::common::make_array<ir::generic>(arena_, generics_out);
    out->ports = hb::common::make_array<ir::port>(arena_, ports);
    out->signals = hb::common::make_array<ir::signal>(arena_, signals_);
    out->enum_types = hb::common::make_array<ir::enum_type>(arena_, enum_types_out);
    out->record_types = hb::common::make_array<ir::record_type>(arena_, record_types_out);
    // Every unconstrained-function specialization any call site needed,
    // lazily built throughout this whole run() (see
    // lower_unconstrained_call); appended after the ordinary functions
    // above, in first-needed order.
    functions_out.insert(functions_out.end(), specializations_.begin(), specializations_.end());
    out->functions = hb::common::make_array<ir::function>(arena_, functions_out);
    out->assigns = hb::common::make_array<ir::concurrent_assign>(arena_, assigns);
    out->processes = hb::common::make_array<ir::process>(arena_, processes);
    out->instances = hb::common::make_array<ir::instance>(arena_, instances);
    return out;
}

} // namespace

bool fold_package_constants(hb::common::diagnostic_engine &diagnostics,
                            const std::string &file_name, const package_decl &decl,
                            const package_body *body, constant_table &out,
                            record_constant_table &out_records)
{
    bool ok = true;
    for (const constant_decl &c : decl.constants) {
        const expr *value_expr = c.value;
        if (!value_expr && body) {
            for (const constant_decl &bc : body->constants) {
                if (to_lower(bc.name) == to_lower(c.name)) {
                    value_expr = bc.value;
                    break;
                }
            }
        }
        if (!value_expr) {
            diagnostics.report(
                hb::common::severity::error, {file_name, c.line, c.column},
                std::format("deferred constant '{}' has no value in the package body", c.name));
            ok = false;
            continue;
        }
        if (value_expr->kind == expr_kind::record_aggregate) {
            // Not folded here at all: only lower() itself (run on
            // whichever architecture references this constant) has the
            // record type's own fields resolved, which this
            // package-scoped function never builds.
            out_records[to_lower(c.name)] = {c.type.name, value_expr};
            continue;
        }
        std::optional<long long> value = fold_const_expr(*value_expr, out);
        if (!value) {
            diagnostics.report(
                hb::common::severity::error, {file_name, c.line, c.column},
                std::format("constant '{}' needs a value that is a plain integer "
                            "expression (literals, other already-defined constants, and "
                            "+, -, *, / between them; this is not general constant folding)",
                            c.name));
            ok = false;
            continue;
        }
        out[to_lower(c.name)] = *value;
    }
    return ok;
}

entity_registry build_entity_registry(std::span<const entity_decl *const> entities,
                                      std::span<const architecture_decl *const> architectures)
{
    entity_registry registry;
    for (const entity_decl *e : entities) {
        entity_signature sig;
        for (const generic_decl &g : e->generics) {
            sig.generic_names.push_back(g.name);
        }
        for (const port_decl &p : e->ports) {
            sig.port_names.push_back(p.name);
        }
        registry[to_lower(e->name)] = std::move(sig);
    }
    for (const architecture_decl *a : architectures) {
        auto it = registry.find(to_lower(a->entity_name));
        if (it != registry.end()) {
            it->second.architecture_names.push_back(a->name);
        }
    }
    return registry;
}

ir::module *lower(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                  const std::string &file_name, const entity_decl &entity,
                  const architecture_decl &architecture, const constant_table &visible_constants,
                  const entity_registry &entities, const lower_options &options,
                  std::span<const type_decl> visible_types,
                  std::span<const function_decl> visible_functions,
                  const record_constant_table &visible_record_constants,
                  std::span<const component_decl> visible_components)
{
    lowerer l(arena, diagnostics, file_name, visible_constants, entities, options, visible_types,
              visible_functions, visible_record_constants, visible_components);
    return l.run(entity, architecture);
}

} // namespace hb::vhdl
