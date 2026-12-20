// lower.cpp - lowers one entity+architecture pair into an IR module.
// SPDX-License-Identifier: Apache-2.0
#include "vhdl/const_eval.hpp"
#include "vhdl/lower.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/case.hpp"
#include "ir/walk.hpp"

namespace hb::vhdl
{

namespace
{

using hb::common::to_lower;

// Every vector-family type name this project lowers (std_logic_vector, std_ulogic_vector,
// bit_vector, unsigned, signed). Recognizes a genuinely unconstrained one (no range at all),
// i.e. real VHDL's polymorphic-width subprogram parameter (see lower_function_specialization).
bool is_vector_family_type_name(std::string_view lname)
{
    return lname == "std_logic_vector" || lname == "std_ulogic_vector" || lname == "bit_vector" ||
           lname == "unsigned" || lname == "signed";
}

// VHDL std_logic/std_ulogic has nine values; SV has four (0, 1, x, z). This is the default
// 'nine-value' map (docs/PLAN.md section 5): weak values collapse to their strength-implied value,
// and everything else unknown becomes 'x'. Empty result means `c` is not a std_logic value.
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

ir::binary_op map_binary_op(binary_op op)
{
    switch (op) {
    case binary_op::ADD:
        return ir::binary_op::ADD;
    case binary_op::SUB:
        return ir::binary_op::SUB;
    case binary_op::MUL:
        return ir::binary_op::MUL;
    case binary_op::DIV:
        return ir::binary_op::DIV;
    case binary_op::REM:
        return ir::binary_op::REM;
    case binary_op::MOD: // handled specially in lower_expr; see lowerer::lower_mod
    case binary_op::POW: // handled specially in lower_expr; see lowerer::lower_pow
        break;
    case binary_op::CONCAT:
        return ir::binary_op::CONCAT;
    case binary_op::EQ:
        return ir::binary_op::EQ;
    case binary_op::NEQ:
        return ir::binary_op::NEQ;
    case binary_op::LT:
        return ir::binary_op::LT;
    case binary_op::LTE:
        return ir::binary_op::LTE;
    case binary_op::GT:
        return ir::binary_op::GT;
    case binary_op::GTE:
        return ir::binary_op::GTE;
    case binary_op::LOGICAL_AND:
        return ir::binary_op::LOGICAL_AND;
    case binary_op::LOGICAL_OR:
        return ir::binary_op::LOGICAL_OR;
    case binary_op::LOGICAL_XOR:
        return ir::binary_op::LOGICAL_XOR;
    case binary_op::LOGICAL_NAND:
        return ir::binary_op::LOGICAL_NAND;
    case binary_op::LOGICAL_NOR:
        return ir::binary_op::LOGICAL_NOR;
    case binary_op::LOGICAL_XNOR:
        return ir::binary_op::LOGICAL_XNOR;
    }
    return ir::binary_op::ADD; // unreachable
}

ir::severity_level map_severity_level(severity_level s)
{
    switch (s) {
    case severity_level::NOTE:
        return ir::severity_level::NOTE;
    case severity_level::WARNING:
        return ir::severity_level::WARNING;
    case severity_level::ERROR:
        return ir::severity_level::ERROR;
    case severity_level::FAILURE:
        return ir::severity_level::FAILURE;
    }
    return ir::severity_level::ERROR; // unreachable
}

// 'length, 'left, 'right, 'high and 'low of a declared type.
std::optional<long long> type_bound(const ir::type &t, const std::string &attribute)
{
    if (!t.width_expr.empty() || t.array_left_expr || t.is_string || !t.record_type_name.empty() ||
        !t.enum_type_name.empty()) {
        return std::nullopt;
    }
    bool array = t.array_depth > 0;
    long long left = array ? t.array_left : t.low + t.width - 1;
    long long right = array ? t.array_right : t.low;
    if (attribute == "length") {
        return std::abs(left - right) + 1;
    }
    if (attribute == "left" || attribute == "right") {
        return attribute == "left" ? left : right;
    }
    if (attribute == "high" || attribute == "low") {
        return attribute == "high" ? std::max(left, right) : std::min(left, right);
    }
    return std::nullopt;
}

bool uses_real_math(const expr &e);

// Whether any expression in `body` names `lname`, in any case.
bool mentions(std::span<ir::stmt *const> body, const std::string &lname)
{
    bool found = false;
    auto visit = [&](auto &&self, const ir::expr *e) -> void {
        if (!e || found) {
            return;
        }
        found = e->kind == ir::expr_kind::NAME && to_lower(e->text) == lname;
        ir::for_each_child(*e, [&](const ir::expr &child) { self(self, &child); });
    };
    ir::for_each_stmt(body, [&](const ir::stmt &s) {
        for (const ir::expr *e :
             {s.index, s.target_expr, s.value, s.selector, s.loop_first_expr, s.loop_last_expr}) {
            visit(visit, e);
        }
        for (const ir::if_branch &b : s.branches) {
            visit(visit, b.condition);
        }
        for (const ir::expr *arg : s.assert_args) {
            visit(visit, arg);
        }
    });
    return found;
}

namespace
{

// 'r.f', lowercase, for a field selected off a name; "" for anything else. A record holds no
// record, so there is no longer path.
std::string field_path(const expr &e)
{
    if (e.kind != expr_kind::FIELD || e.a->kind != expr_kind::NAME) {
        return {};
    }
    return to_lower(e.a->text) + "." + to_lower(e.text);
}

} // namespace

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
            std::span<const component_decl> visible_components,
            const vector_constant_table &vector_constants)
        : arena_(arena), diagnostics_(diagnostics), file_name_(std::move(file_name)),
          constants_(constants), entities_(entities), options_(options),
          visible_types_(visible_types), visible_functions_(visible_functions),
          record_constants_(visible_record_constants), vector_constants_(vector_constants),
          visible_components_(visible_components)
    {
    }

    ir::module *run(const entity_decl &entity, const architecture_decl &architecture);
    ir::type_package *run_package_types(std::string_view name, std::span<const type_decl> types);

  private:
    void report(int line, int column, std::string message);
    const ir::type *lookup(std::string_view name);
    const ir::type *find_symbol(const std::string &lname) const;
    void use_package_constant(const std::string &lname);
    std::string_view field_spelling(std::string_view record, std::string_view field) const;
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
    // A function local's ':= <value>', as the assignment each call starts with.
    ir::stmt *lower_local_initializer(const variable_decl &v, const ir::type &t);
    void lower_constant(const constant_decl &c);
    std::optional<ir::type> constant_type(const constant_decl &c);
    // Whether `e`'s value can change with a parameter override.
    bool depends_on_generic(const expr &e) const;
    // Everything a conversion-time fold may name: constants, generics and loop variables.
    constant_view constant_scope() const;
    // A generic `e` depends on that has no value to convert with, else empty.
    std::string_view unvalued_generic_in(const expr &e) const;
    // Records that `condition`, built from generics, was assumed true by this conversion.
    void require_at_elaboration(ir::expr *condition, int line, int column);
    void require_bound(ir::expr *bound, long long value, int line, int column);
    void observe_instance_generics(const instance_decl &inst,
                                   std::span<const ir::connection> generics);
    const_eval_context eval_context() const;
    std::optional<int> resolve_string_length(const subtype_indication &t);
    std::optional<ir::type> resolve_vector_width(const subtype_indication &t);
    bool is_unconstrained_param_name(std::string_view lname) const;
    void lower_type_decl(const type_decl &t);
    // The IR form of each enumeration or record among `types`, in declaration order.
    void collect_types(std::span<const type_decl> types, std::vector<ir::enum_type> &enums,
                       std::vector<ir::record_type> &records);
    bool is_package_type(std::string_view name) const;
    void lower_array_type_decl(const type_decl &t);
    void lower_record_type_decl(const type_decl &t);
    struct target_selector {
        ir::expr *index = nullptr;
        std::string_view field;
        ir::expr *whole = nullptr; // a deeper target, replacing both
    };
    target_selector lower_target_selector(std::string_view target, const expr *index,
                                          std::string_view field, const expr *whole, int line,
                                          int column);
    void lower_concurrent_assign(const concurrent_assign &a,
                                 std::vector<ir::concurrent_assign> &out);
    ir::expr *lower_expr(const expr &e);
    ir::expr *lower_pow(const expr &e);
    ir::expr *lower_mod(const expr &e);
    ir::expr *lower_resize(const expr &e);
    bool is_vector_value(const expr &e);
    ir::expr *sized(const expr &e, ir::expr *lowered);
    bool is_signed_value(const expr &e);
    ir::expr *lower_cast_resize(const expr &argument, const expr &width, const expr *product);
    ir::expr *lower_record_aggregate(const expr &e, std::string_view record_name = {});
    ir::expr *lower_pattern(const expr &e, const ir::type &expected);
    ir::expr *int_literal(long long value);
    void require_array_value(const expr &value, const ir::type &target);
    void lower_report(const expr &e, ir::stmt &out);
    ir::expr *lower_abs(const expr &e);
    ir::expr *lower_rotate(const expr &e, bool is_left);
    ir::expr *lower_to_integer(const expr &e);
    std::optional<bool> numeric_signedness(const expr &e);
    ir::expr *integer_operand(const expr &e, ir::expr *lowered);
    // 'to_unsigned(value, width)' and 'to_signed', as a size cast.
    ir::expr *lower_to_vector(const expr &e, bool is_signed);
    // 'length, 'left, 'high and 'low of a declared vector or array.
    ir::expr *lower_bound_attribute(const expr &e);
    ir::expr *lower_expr_as(const expr &e, const ir::type &expected);
    ir::expr *lower_string_literal(const expr &e);
    ir::expr *lower_char_literal(const expr &e);
    ir::expr *to_zero_based(ir::expr *one_based_index);
    ir::expr *lower_slice_read(const expr &e);
    // The type of a name, field, element or slice; nullopt, silently, for anything else.
    std::optional<ir::type> prefix_type(const expr &e);
    bool has_spare_codes(const expr &selector, std::span<const ir::case_choice> cases);
    // Bits hi..lo of a lowered operand, folded into one select: SV has none on a select or cast.
    ir::expr *bit_range(ir::expr *value, int hi, int lo);
    struct operand_info {
        int width;
        bool is_signed;
        int low = 0; // the operand's own lowest index, when it is a declared object
    };
    std::optional<operand_info> resolve_operand_info(const expr &e);
    std::optional<int> expression_width(const expr &e);
    std::optional<ir::type> symbolic_type(const expr &e);
    std::optional<ir::type> symbolic_product(const expr &e);
    ir::expr *lower_symbolic_call(const expr &e, const function_decl &f, std::size_t index,
                                  const ir::type &arg);
    ir::expr *binary_node(ir::binary_op op, ir::expr *a, ir::expr *b);
    ir::expr *name_node(std::string_view text);
    ir::expr *symbolic_bound(const ir::type &t, const std::string &attribute);
    bool keep_symbolic_loop(const stmt &s, std::vector<ir::stmt *> &out);
    ir::stmt *kept_loop(const stmt &s, bool ascending);
    void lower_generic_for_generate(const for_generate_decl &g, std::vector<type_decl> &all_types);
    // A function's parameters and locals: what they hide comes back when it ends.
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): an aggregate, built with braces
    struct function_scope {
        struct hidden {
            std::string name;
            std::optional<ir::type> symbol;
            bool variable;
        };
        lowerer &self;
        std::vector<hidden> names;
        bool add(std::string_view name)
        {
            std::string lname = to_lower(name);
            for (const hidden &h : names) {
                if (h.name == lname) {
                    return false;
                }
            }
            auto it = self.symbols_.find(lname);
            names.push_back({lname,
                             it != self.symbols_.end() ? std::optional(it->second) : std::nullopt,
                             self.variable_names_.contains(lname)});
            return true;
        }
        ~function_scope()
        {
            for (const hidden &h : names) {
                self.symbols_.erase(h.name);
                self.variable_names_.erase(h.name);
                if (h.symbol) {
                    self.symbols_[h.name] = *h.symbol;
                }
                if (h.variable) {
                    self.variable_names_.insert(h.name);
                }
            }
        }
    };
    std::optional<int> returned_width(const function_decl &f, const constant_table &scalars);
    long long lowest_index(const expr &e);
    void lower_generic(const generic_decl &g, const entity_decl &entity, constant_table &fold_scope,
                       std::vector<ir::generic> &generics_out);
    void lower_declarations(const architecture_decl &architecture);
    void lower_port(const port_decl &p, std::vector<ir::port> &ports);
    void lower_shared_variable(const shared_variable_decl &v);
    void check_single_drivers();
    ir::expr *lower_name(const expr &e);
    ir::expr *lower_bit_literal(const expr &e);
    ir::expr *lower_vector_literal(const expr &e);
    ir::expr *lower_binary(const expr &e);
    ir::expr *lower_call(const expr &e);
    ir::expr *lower_element_read(const expr &e, const ir::type &array_type);
    std::optional<ir::expr *> lower_builtin_call(const expr &e, const std::string &lcallee);
    ir::expr *lower_attribute(const expr &e);
    ir::expr *lower_indexed(const expr &e);
    ir::expr *lower_field(const expr &e);
    std::optional<int> operand_width(const expr &e);
    std::optional<int> binary_width(const expr &e);
    std::optional<int> call_width(const expr &e);
    std::optional<ir::type> slice_type(const expr &e);
    std::optional<ir::type> lower_string_subtype(const subtype_indication &t);
    std::optional<int> result_width(const expr &e, const function_decl &f, constant_table &scalars,
                                    std::string &suffix);
    std::optional<bool> lower_edge_process(const process_stmt &p, ir::process &out);
    const entity_signature *instance_signature(const instance_decl &inst);
    void type_connections(const entity_signature &entity, std::vector<ir::connection> &ports);
    void lower_typed_generic(const generic_decl &g, std::vector<ir::generic> &out);
    ir::expr *lower_variable_rotate(const expr &e, bool is_left, const operand_info &info);
    ir::expr *placeholder();
    ir::stmt *lower_stmt(const stmt &s);
    std::optional<ir::type> assignment_type(std::string_view target, const expr *index,
                                            std::string_view field, const expr *whole);
    bool assigns_nothing(const stmt &s);
    ir::stmt *fill_possibly_null_slice(const stmt &s);
    std::vector<ir::stmt *> lower_stmts(std::span<stmt *> in);
    void lower_for_loop_stmt(const stmt &s, std::vector<ir::stmt *> &out);
    ir::expr *lower_unconstrained_call(const expr &e, const function_decl &f);
    void lower_function_specialization(const function_decl &f,
                                       const std::vector<std::size_t> &param_indices, int width,
                                       const constant_table &scalars,
                                       const std::string &mangled_name);
    static std::optional<std::pair<std::string_view, ir::clock_edge>>
    recognize_clock_edge(const expr &cond);
    // '<signal> = '0'|'1'' on a one-bit signal or port.
    std::optional<ir::async_control> recognize_async_control(const expr &cond) const;
    bool lower_process(const process_stmt &p, ir::process &out, int process_index);
    // Records the variable names in 'r' into 'seen', and into 'repeated_variables_' any that
    // two processes use or a for-generate copies.
    void note_variables(const concurrent_region &r, bool is_copied,
                        std::unordered_set<std::string> &seen);
    void lower_comb_process(const process_stmt &p, ir::process &out, int process_index);
    // The field 'signal.field' of a record signal, and its type; none if there is no such one.
    std::optional<std::pair<ir::expr *, ir::type>> field_value(const std::string &path);
    // The fields a process reads of the record 'lname' when copies of those alone will do.
    std::vector<std::string> fields_to_copy(const std::string &lname,
                                            const std::unordered_set<std::string> &reads);
    // Adds a copy of 'value', the signal or field 'path', for the process to read instead.
    void add_read_copy(const std::string &path, int process_index, const ir::type &t,
                       ir::expr *value, std::span<ir::expr *> init,
                       std::vector<ir::stmt *> &snapshots);
    void write_to_original(ir::expr *lowered, std::string_view target);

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
                                std::string_view entity_name, std::vector<ir::connection> &out,
                                std::span<const port_decl *const> ports = {});
    // Completes `ports` for every port of `entity` that the port map left out or 'open'.
    bool connect_omitted_ports(const instance_decl &inst, const entity_signature &declared,
                               const entity_signature &entity, std::vector<ir::connection> &ports);
    ir::expr *constant_default(const expr &e);
    static void give_fill_width(ir::expr *actual, const subtype_indication &type);
    void lower_component_decl(const component_decl &c);

    // Lowers one architecture-local 'function' into a separate ir::function (docs/CHECKLIST.md M4's
    // "subprograms") and registers it in functions_, so only later calls are recognized. Returns
    // nullopt, having reported why, on a name collision or a lowering failure.
    std::optional<ir::function> lower_function_decl(const function_decl &f);

    // '--opt nine-value=error': refuses a literal holding a value with no four-state twin.
    void check_nine_value(const expr &e, std::string_view values);
    // '--opt init-value=error': true, after saying so, for any initial value.
    bool refuses_initial_value(const expr &value, std::string_view what, std::string_view name);
    // Reports each of 'p''s variables that 'find_held' names.
    void refuse_held_variables(const process_stmt &p,
                               const std::unordered_set<std::string> &variables);
    // '--opt state-variable=error': the variables a process may read before assigning them.
    void find_held(std::span<stmt *> body, const std::unordered_set<std::string> &variables,
                   std::unordered_set<std::string> &assigned, std::set<std::string> &held);

    // Lowers one element of a memory's initial value (docs/CHECKLIST.md M4): a literal only.
    // Elaboration-time initializers are always literals, so a general expression, even one that
    // folds, is rejected. Returns nullptr, having reported why.
    void reject_dropped_initial_value(const expr &value, std::string_view what,
                                      std::string_view name);
    // Lowers an array-typed signal's ':=' default (positional list or others_fill) into `out`, one
    // literal per element, matching `t.array_depth`. Reports an error and leaves `out` empty for
    // anything else (a bare default, a wrong element count, or a non-literal element).
    void lower_array_initial_value(const expr &default_value, const ir::type &t,
                                   std::string_view signal_name, std::vector<ir::expr *> &out);

    // Lowers a concurrent assert into a synthetic, always-re-evaluating process holding just that
    // assertion. A concurrent assertion already re-evaluates whenever what it reads changes, the
    // meaning a combinational process has, so no new IR shape is needed.
    ir::process lower_concurrent_assert(const concurrent_assert &a);

    // Where declarations and statements currently go: the module, or a generate block.
    struct region_builder {
        std::vector<ir::signal> signals;
        std::vector<ir::localparam> localparams;
        std::vector<ir::concurrent_assign> assigns;
        std::vector<ir::process> processes;
        std::vector<ir::instance> instances;
        std::vector<ir::generate *> generates;
        std::vector<ir::expr *> width_checks;
    };
    void lower_region(const concurrent_region &r, std::vector<type_decl> &all_types);
    void lower_signal(const signal_decl &s);
    void lower_for_generate(const for_generate_decl &g, std::vector<type_decl> &all_types);
    void lower_if_generate(const if_generate_decl &g, std::vector<type_decl> &all_types);
    ir::region lower_generate_scope(const concurrent_region &body,
                                    std::vector<type_decl> &all_types);
    void add_generate(std::string_view label, std::vector<ir::generate_arm> &arms);
    ir::region finish_region(const region_builder &builder);

    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::string file_name_;
    const constant_table &constants_; // package constants visible here, lowercase key
    // The one integer-family parameter's resolved value, while specializing a function whose
    // return type is sized by it rather than by any unconstrained vector parameter (see
    // lower_function_specialization's own `scalar_param_idx`); empty outside such a call.
    constant_table scalar_param_values_;
    // Lowercase specialization name -> the argument positions its function doesn't take.
    std::unordered_map<std::string, std::vector<std::size_t>> dropped_params_;
    const entity_registry &entities_; // every entity in the design, lowercase key
    lower_options options_;
    std::span<const type_decl> visible_types_;         // from a used package, see run()
    std::span<const function_decl> visible_functions_; // from a used package, see run()
    const record_constant_table &record_constants_;    // package record constants, lowercase key
    const vector_constant_table &vector_constants_;
    std::unordered_map<std::string, ir::type> package_symbols_; // those declared as localparams
    std::unordered_set<std::string> materializing_;
    std::span<const component_decl> visible_components_; // from a used package, see run()
    std::unordered_map<std::string, ir::type> symbols_;  // in-scope names, lowercase key
    std::unordered_map<std::string, std::string_view>
        spelling_;                                       // lowercase key -> declared spelling
    std::unordered_set<std::string> declared_names_;     // every name ever declared, lowercase
    std::unordered_set<std::string> repeated_variables_; // lowercase; see note_variables
    std::unordered_set<std::string> variable_names_;     // in-scope variables, lowercase
    std::unordered_map<std::string, std::string_view> raw_shadow_; // active during one comb process
    // Of the copies that stand for one field of a record: the 'signal.field' each copies.
    std::unordered_map<std::string_view, std::string> field_copies_;
    // Each signal's initial values, lowercase, for the copy a comb process reads.
    std::unordered_map<std::string, std::span<ir::expr *>> initial_values_;
    region_builder root_;
    region_builder *region_ = &root_;
    std::string label_prefix_; // of the flattened generates being lowered
    int process_index_ = 0;
    std::unordered_set<std::string> symbolic_loops_; // variables of loops kept as loops
    std::optional<ir::type> symbolic_param_; // of a generic-width specialization being built
    bool left_out_ = false; // lowering an if-generate arm the known generic values don't take
    int real_loops_ = 0;    // how many kept (not unrolled) loops enclose the statement

    // One declared enumeration type's encoding: `name` is its original spelling (for
    // lower_subtype), `width` its ceil(log2(count)) encoding width, and `literal_spellings` its
    // literals' original spellings in encoding order.
    struct enum_info {
        std::string_view name;
        int width = 0;
        std::vector<std::string_view> literal_spellings;
    };
    std::unordered_map<std::string, enum_info> enum_types_;           // lowercase type name
    std::unordered_map<std::string, std::string_view> enum_literals_; // lowercase literal name ->
                                                                      // its original spelling

    // One declared array type's shape: `depth` elements, each `element`.
    struct array_info {
        ir::type element;
        int left = 0;
        int right = 0;
        const ir::expr *left_expr = nullptr; // set when a bound depends on a generic
        const ir::expr *right_expr = nullptr;
        bool unconstrained = false; // 'array (natural range <>)'
        bool descending = false;    // declared with 'downto'
    };
    std::optional<ir::type> lower_array_subtype(const subtype_indication &t,
                                                const array_info &info);
    std::unordered_map<std::string, array_info> array_types_; // lowercase type name
    static ir::type array_of(const array_info &info, int left, int right);

    // One declared record type's shape: `name` is its own original
    // spelling, `fields` its fields' (lowercase key, original spelling,
    // resolved type) in declaration order.
    struct record_info {
        std::string_view name;
        std::vector<std::tuple<std::string, std::string_view, ir::type>> fields;
        std::size_t after_localparams = 0;
        std::size_t after_functions = 0;
    };
    // Lowercase type name. Ordered: the first record with matching fields is taken.
    std::map<std::string, record_info> record_types_;
    // The record type of the port `name`, or null.
    const record_info *port_record(std::span<const port_decl *const> ports,
                                   std::string_view name) const;
    static bool same_field_order(const record_info &a, const record_info &b);
    // Given the same field names: does each have the same type in both?
    static bool same_field_types(const record_info &a, const record_info &b);

    // One of this entity's declared generics: `name` is its original spelling (for symbolic
    // emission, see resolve_vector_width); `value` is its default's folded value, used only for
    // internal bookkeeping (see ir::type::width_expr).
    struct generic_info {
        std::string_view name;
        std::optional<long long> value; // unset: no default and no agreed instance value
    };
    std::unordered_map<std::string, generic_info> generics_; // lowercase name

    // One architecture-local 'constant'. `value` is set for integer and boolean ones, folded at
    // the generics' defaults; `generic_dependent` ones must stay symbolic in the output.
    struct local_constant {
        std::string_view name;
        std::optional<long long> value;
        bool generic_dependent = false;
    };
    std::unordered_map<std::string, local_constant> local_constants_; // lowercase name
    std::vector<ir::expr *> elaboration_checks_;
    std::unordered_set<std::string> checked_sites_; // "line:column:value", one check each
    function_table constant_functions_; // every visible function, for conversion-time calls
    std::unordered_set<std::string> local_function_names_; // the architecture's own, lowercase

    // One 'component' declared in this architecture (docs/CHECKLIST.md M4): its generic and port
    // names, in declaration order. An instantiation is checked against this, never against the
    // entity it binds to by name (see instance_decl).
    std::unordered_map<std::string, entity_signature> components_; // lowercase name

    // One 'function' declared in this architecture (docs/CHECKLIST.md M4's "subprograms"): its
    // spelling and parameter count, enough to check a call. Every call site is emitted with this
    // spelling, not the call's own, as an instance uses its entity's name.
    struct function_info {
        std::string_view name;
        std::size_t param_count = 0;
        // Each parameter's lowered type, parallel to param_count -- picks
        // the right literal reading for a call argument (see lower_expr_as).
        std::vector<ir::type> param_types;
        ir::type return_type;
    };
    std::unordered_map<std::string, function_info> functions_; // lowercase name

    // A function with a genuinely unconstrained vector parameter (NEORV32's 'or_reduce_f(d :
    // std_ulogic_vector)'). No single SV signature exists, so it is kept raw; each call lazily
    // builds or reuses one concrete-width specialization (lower_function_specialization).
    std::unordered_map<std::string, const function_decl *> unconstrained_functions_;

    // Specializations built so far (mangled name, e.g. 'or_reduce_f_8', lowercase-keyed for dedup).
    std::unordered_set<std::string> specialized_names_;
    // The module's functions in completion order, so a callee always precedes its caller.
    std::vector<ir::function> functions_out_;
    // Set while a specialization's body is lowered, so a self-call at the same width is a clear
    // "recursion isn't supported" error, as for ordinary functions, instead of unbounded C++
    // recursion.
    std::unordered_set<std::string> specializing_names_;

    // While lowering one specialization: each unconstrained parameter's name (several if
    // they share a width, e.g. 'sel_suv_f's 't'/'f'), so 'length/'low/'high resolve.
    // Saved and restored around each one, like loop_vars_, in case one calls another.
    std::optional<std::pair<std::vector<std::string>, int>> unconstrained_param_width_;
    int unconstrained_width() const
    {
        return unconstrained_param_width_ ? unconstrained_param_width_->second : 0;
    }

    // The enclosing function's declared return type, so an ambiguous
    // literal 'return' picks the right reading (see lower_expr_as).
    // Saved/restored the same way unconstrained_param_width_ is.
    std::optional<ir::type> current_return_type_;

    // A for-generate's loop variable while lowering one unrolled iteration (lower_for_generate): a
    // reference folds through the constants_/generics_ lookup to this iteration's literal. It never
    // reaches emitted text, since the loop is fully unrolled (see for_generate_decl).
    std::unordered_map<std::string, long long> loop_vars_; // lowercase name

    // Every whole-signal driver (a concurrent assignment, or a process
    // that writes to it) seen so far, keyed lowercase. Checked once, in
    // run(), for real hardware's "exactly one driver" rule.
    std::unordered_map<std::string, std::vector<std::pair<int, int>>> driver_sites_;

    bool ok_ = true;
};

void lowerer::report(int line, int column, std::string message)
{
    diagnostics_.report(hb::common::severity::ERROR, {file_name_, line, column},
                        std::move(message));
    ok_ = false;
}

// A field's name as its record declares it: SV is case-sensitive, VHDL isn't.
std::string_view lowerer::field_spelling(std::string_view record, std::string_view field) const
{
    if (auto it = record_types_.find(to_lower(record)); it != record_types_.end()) {
        for (const auto &[field_lname, field_name, field_type] : it->second.fields) {
            if (field_lname == to_lower(field)) {
                return field_name;
            }
        }
    }
    return field;
}

const ir::type *lowerer::find_symbol(const std::string &lname) const
{
    if (auto it = symbols_.find(lname); it != symbols_.end()) {
        return &it->second;
    }
    auto it = package_symbols_.find(lname);
    return it != package_symbols_.end() ? &it->second : nullptr;
}

const ir::type *lowerer::lookup(std::string_view name)
{
    std::string lname = to_lower(name);
    // A generic or loop variable of the same name hides a package's constant.
    if (!symbols_.contains(lname) && !generics_.contains(lname) && !loop_vars_.contains(lname)) {
        use_package_constant(lname);
    }
    return find_symbol(lname);
}

void lowerer::use_package_constant(const std::string &lname)
{
    auto it = vector_constants_.find(lname);
    if (it == vector_constants_.end() || package_symbols_.contains(lname) ||
        !materializing_.insert(lname).second) {
        return;
    }
    const constant_decl &c = it->second;
    // Its declaration sees package names only, never this module's.
    std::unordered_map<std::string, ir::type> symbols;
    std::unordered_map<std::string, generic_info> generics;
    std::unordered_map<std::string, long long> loop_vars;
    std::unordered_map<std::string, std::string_view> raw_shadow;
    auto swap_scope = [&] {
        symbols.swap(symbols_);
        generics.swap(generics_);
        loop_vars.swap(loop_vars_);
        raw_shadow.swap(raw_shadow_);
    };
    swap_scope();
    std::optional<ir::type> t = constant_type(c);
    ir::expr *value = t ? lower_expr_as(*c.value, *t) : nullptr;
    swap_scope();
    materializing_.erase(lname);
    if (!value || !t) {
        return;
    }
    if (value->kind == ir::expr_kind::BIT_VECTOR_CONST && t->width_expr.empty() &&
        static_cast<int>(value->text.size()) != t->width) {
        report(c.line, c.column,
               std::format("constant '{}' is {} bits wide, but its value has {}", c.name, t->width,
                           value->text.size()));
    } else if (declare_unique(c.name, c.line, c.column, "package constant")) {
        package_symbols_[lname] = *t;
        spelling_[lname] = c.name;
        root_.localparams.push_back(ir::localparam{c.name, *t, value, functions_out_.size()});
    }
}

void lowerer::declare(std::string_view name, ir::type t)
{
    std::string lname = to_lower(name);
    symbols_[lname] = t;
    spelling_[lname] = name;
}

// Checks `name` (case-insensitively) against every name declared so far in this module. Ports,
// signals and process variables all share one SV module scope, so a collision would emit invalid SV
// silently, not a VHDL-level error. Reports and returns false on collision.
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
    std::copy(s.begin(), s.end(), data);
    return {data, s.size()};
}

// Resolves one range bound: an empty `name` means `offset` is the literal; otherwise `name` must be
// a visible package constant and the bound is its value plus `offset`. Generic references are
// checked first in resolve_vector_width and stay symbolic there, not baked into a number.
std::optional<int> lowerer::resolve_bound(std::string_view name, int offset, int line, int column)
{
    if (name.empty()) {
        return offset;
    }
    std::string lname = to_lower(name);
    if (auto scalar_it = scalar_param_values_.find(lname);
        scalar_it != scalar_param_values_.end()) {
        return static_cast<int>(scalar_it->second) + offset;
    }
    auto local = local_constants_.find(lname);
    if (const auto *found = local != local_constants_.end() ? &local->second : nullptr;
        found && found->value) {
        if (found->generic_dependent) {
            report(line, column,
                   std::format("constant '{}' depends on a generic, so here it can only size a "
                               "vector's own width, as '<constant>[+N|-N] downto 0'",
                               name));
            return std::nullopt;
        }
        return static_cast<int>(*found->value) + offset;
    }
    auto it = constants_.find(lname);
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

// Resolves a for-generate's range bound. Unlike resolve_bound (see resolve_vector_width), a generic
// or enclosing loop variable is accepted too: the loop is unrolled anyway, so nothing stays
// symbolic and baking the value in is harmless. Not just a package constant.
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
    // A generic, or a constant derived from one, is baked into the structure: check it.
    expr symbol;
    symbol.kind = expr_kind::NAME;
    symbol.text = name;
    if (depends_on_generic(symbol)) {
        std::optional<long long> value = fold_const_expr(symbol, constant_scope(), eval_context());
        if (!value) {
            report(line, column,
                   std::format("'{}' decides how much hardware is built, but has no default "
                               "and no single value from an instantiation",
                               name));
            return std::nullopt;
        }
        require_bound(lower_expr(symbol), *value, line, column);
        return static_cast<int>(*value) + offset;
    }
    auto local = local_constants_.find(lname);
    if (const auto *found = local != local_constants_.end() ? &local->second : nullptr;
        found && found->value) {
        return static_cast<int>(*found->value) + offset;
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

// A sequential for loop's bound (see stmt_kind::for_loop): either the ordinary shape (delegated to
// resolve_generate_bound) or '<attribute_base>'length [+N|-N]', resolved against the unconstrained
// parameter being specialized (as in resolve_vector_width's first_bound_attribute_base).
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
    return unconstrained_width() + offset;
}

// A bound that must be a general expression, e.g. '(d'length/4)-1' (a for loop bound or a
// constant-bounded slice): folded like lower_pow's '**' operand, plus an unconstrained parameter's
// 'length/'high/'low while one is specialized.
std::optional<int> lowerer::fold_bound_expr(const expr &e)
{
    const_eval_context context = eval_context();
    if (unconstrained_param_width_) {
        context.unconstrained_names = &unconstrained_param_width_->first;
        context.unconstrained_width = unconstrained_width();
    }
    std::optional<long long> folded = fold_const_expr(e, constant_scope(), context);
    if (!folded) {
        report(e.line, e.column,
               "this bound must fold, at conversion time, to a literal, constant, generic, "
               "enclosing loop variable, or a '<param>'length/'high/'low expression on an "
               "unconstrained parameter currently being specialized");
        return std::nullopt;
    }
    return static_cast<int>(*folded);
}

// Whether `lname` (lowercase) is one of the unconstrained parameters being specialized
// (lower_function_specialization). More than one only when they all had to agree on the same actual
// width.
bool lowerer::is_unconstrained_param_name(std::string_view lname) const
{
    if (!unconstrained_param_width_) {
        return false;
    }
    const std::vector<std::string> &names = unconstrained_param_width_->first;
    return std::find(names.begin(), names.end(), lname) != names.end();
}

// Resolves a 'string' subtype's declared length: the ordinary shape (as resolve_vector_width does),
// or the 'string'-only '<name>'length [+|-|*|/ N]' low bound against the parameter being
// specialized. Always a clear error on failure.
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
    int width = unconstrained_width();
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

// Resolves a vector subtype's width (`is_signed` set by caller). Constant bounds: resolve_bound.
// A generic as HIGH bound (optional '+N'/'-N'), literal 0 LOW, 'downto', stays symbolic
// (ir::type::width_expr); other generic shapes fall to resolve_bound.
std::optional<ir::type> lowerer::resolve_vector_width(const subtype_indication &t)
{
    if (t.ascending) {
        // Bits are numbered from the right in the output, so 'v(0)' would name the wrong end.
        report(t.line, t.column,
               "a vector with a 'to' range isn't supported yet (only 'downto'): its bits would "
               "come out reversed");
        return std::nullopt;
    }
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
        long long first = unconstrained_width() + t.first_bound;
        bool is_null_range = t.ascending ? (first > *second) : (first < *second);
        if (is_null_range) {
            report(t.line, t.column,
                   std::format("'{} {} {}' is a null range (zero elements, most likely the "
                               "bounds are swapped); this project has no zero-width signal or "
                               "port",
                               first, t.ascending ? "to" : "downto", *second));
            return std::nullopt;
        }
        ir::type result{static_cast<int>(std::abs(first - *second)) + 1, false, {}, 0, {}, {}};
        result.low = *second;
        result.is_vector = true;
        return result;
    }
    if (!t.ascending && t.second_bound_name.empty() && t.second_bound == 0 &&
        t.second_expr->kind == expr_kind::INT_LITERAL && !t.first_bound_name.empty()) {
        // A generic, or a constant derived from one, keeps the width symbolic.
        std::string lname = to_lower(t.first_bound_name);
        std::optional<long long> symbol_value;
        std::string_view symbol;
        if (auto git = generics_.find(lname); git != generics_.end()) {
            symbol_value = git->second.value;
            symbol = git->second.name;
        } else if (auto local = local_constants_.find(lname);
                   local != local_constants_.end() && local->second.generic_dependent) {
            symbol_value = local->second.value;
            symbol = local->second.name;
        }
        if (!symbol.empty()) {
            // The low bound is the literal 0 here, so the width is the high bit index + 1. With
            // no value to hand it stays symbolic only, and the number is never used.
            long long width = symbol_value ? *symbol_value + t.first_bound + 1 : 2;
            // Zero is possible for an instance that a generate leaves out; SV has no null
            // vector, so the declaration stays symbolic.
            ir::type result{static_cast<int>(std::max(width, 1LL)), false, {}, 0, {}, {}};
            result.is_vector = true;
            result.width_expr =
                arena_string(t.first_bound == 0 ? std::string(symbol)
                                                : std::format("{}{:+}", symbol, t.first_bound));
            return result;
        }
    }
    constant_view scope = constant_scope();
    const_eval_context context = eval_context();
    if (unconstrained_param_width_) {
        context.unconstrained_names = &unconstrained_param_width_->first;
        context.unconstrained_width = unconstrained_width();
    }
    std::optional<long long> first = fold_const_expr(*t.first_expr, scope, context);
    std::optional<long long> second = fold_const_expr(*t.second_expr, scope, context);
    bool symbolic = depends_on_generic(*t.first_expr) || depends_on_generic(*t.second_expr);
    if (!symbolic && (!first || !second)) {
        report(t.line, t.column,
               "a vector's bounds must fold, at conversion time, from literals, constants, "
               "generics and functions of them");
        return std::nullopt;
    }
    if (!symbolic && *first < *second) {
        report(t.line, t.column,
               std::format("'{} downto {}' is a null range (zero elements, most likely the "
                           "bounds are swapped); this project has no zero-width signal or port",
                           *first, *second));
        return std::nullopt;
    }
    // With no value to hand the numbers are never used, only the expressions.
    long long low = second.value_or(0);
    long long high = std::max(first.value_or(low + 1), low);
    ir::type result{static_cast<int>(high - low) + 1, false, {}, 0, {}, {}};
    result.low = static_cast<int>(low);
    result.is_vector = true;
    if (symbolic) {
        result.width_hi_expr = lower_expr(*t.first_expr);
        result.width_lo_expr = lower_expr(*t.second_expr);
        result.width_expr = "generic"; // marks the width as not fixed; never emitted
    }
    return result;
}

// Only the enumeration form reaches here (the parser rejects other 'type' declarations). Literal
// order is encoding order (first literal is 0), matching VHDL and SV defaults. Width is the
// smallest that fits: ceil(log2(count)), minimum 1 bit.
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

// 'type <name> is array (..) of <element>;'. `element` can be any subtype lower_subtype handles
// except another array. A range that depends on a generic stays symbolic.
void lowerer::lower_array_type_decl(const type_decl &t)
{
    if (!declare_unique(t.name, t.line, t.column, "type")) {
        return;
    }
    array_info info;
    if (t.unconstrained) {
        info.unconstrained = true;
    } else if (!t.index_type_name.empty()) {
        auto index = enum_types_.find(to_lower(t.index_type_name));
        if (index == enum_types_.end()) {
            report(t.line, t.column,
                   std::format("'{}' isn't an enumeration type an array can be indexed by",
                               t.index_type_name));
            return;
        }
        info.right = static_cast<int>(index->second.literal_spellings.size()) - 1;
    } else {
        info.descending = !t.ascending;
        constant_view scope = constant_scope();
        std::optional<long long> left = fold_const_expr(*t.first_bound, scope, eval_context());
        std::optional<long long> right = fold_const_expr(*t.second_bound, scope, eval_context());
        bool symbolic = depends_on_generic(*t.first_bound) || depends_on_generic(*t.second_bound);
        if (!symbolic && (!left || !right)) {
            report(
                t.line, t.column,
                std::format("the bounds of array type '{}' must fold at conversion time", t.name));
            return;
        }
        if (!symbolic && (t.ascending ? *left > *right : *left < *right)) {
            report(t.line, t.column,
                   std::format("'{} {} {}' is a null range (zero elements, most likely the "
                               "bounds are swapped); this project has no zero-element array type",
                               *left, t.ascending ? "to" : "downto", *right));
            return;
        }
        // With no value to hand, the numbers only have to say "more than one element".
        info.left = static_cast<int>(left.value_or(t.ascending ? 0 : 1));
        info.right = static_cast<int>(right.value_or(t.ascending ? 1 : 0));
        if (symbolic) {
            info.left_expr = lower_expr(*t.first_bound);
            info.right_expr = lower_expr(*t.second_bound);
        }
    }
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
    info.element = *element;
    array_types_[to_lower(t.name)] = info;
}

ir::type lowerer::array_of(const array_info &info, int left, int right)
{
    ir::type result = info.element;
    result.array_depth = std::abs(left - right) + 1;
    result.array_left = left;
    result.array_right = right;
    result.array_left_expr = info.left_expr;
    result.array_right_expr = info.right_expr;
    result.array_descending = info.descending;
    return result;
}

// 'type <name> is record <field> : <type>; ... end record;'. Field names live in their record's
// namespace (SV accesses them as 'recordvar.field', so they cannot collide with other names). Only
// the type name goes through declare_unique; fields need only be unique within their record.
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
        if (!field_type->record_type_name.empty() || field_type->is_string) {
            report(f.line, f.column,
                   std::format("field '{}' can't be another record or VHDL's 'string' (a "
                               "dynamically-sized string can't be a member of a packed struct, "
                               "and a nested record isn't supported yet)",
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
    record_types_[to_lower(t.name)] =
        record_info{t.name, std::move(fields), region_->localparams.size(), functions_out_.size()};
}

// VHDL's 'string', which only builds message text.
std::optional<ir::type> lowerer::lower_string_subtype(const subtype_indication &t)
{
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
    // The declared length only pre-sizes a local before an indexed write (SV's 'string' never
    // auto-extends). It becomes `ir::type::width`, 0 meaning unresolved: correct only for an
    // unconstrained parameter, which is never indexed before the caller's value arrives.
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

std::optional<ir::type> lowerer::lower_array_subtype(const subtype_indication &t,
                                                     const array_info &info)
{
    if (t.has_constant_range != info.unconstrained) {
        report(t.line, t.column,
               info.unconstrained
                   ? std::format("array type '{}' needs a range here", t.name)
                   : std::format("array type '{}' cannot have a range constraint", t.name));
        return std::nullopt;
    }
    if (!info.unconstrained) {
        return array_of(info, info.left, info.right);
    }
    std::optional<int> first =
        resolve_bound(t.first_bound_name, t.first_bound, t.first_bound_line, t.first_bound_column);
    std::optional<int> second = resolve_bound(t.second_bound_name, t.second_bound,
                                              t.second_bound_line, t.second_bound_column);
    if (!first || !second) {
        return std::nullopt;
    }
    ir::type sized = array_of(info, *first, *second);
    sized.array_descending = !t.ascending; // the range is given here, not by the type
    return sized;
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
        // VHDL's `integer` is at least 32-bit signed (exactly 32 in GHDL, this project's
        // equivalence oracle). `natural`/`positive` are range-constrained subtypes of it, with no
        // range check here, as entity generics also do (see run()'s generic loop).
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
        return lower_string_subtype(t);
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
        result->is_numeric = is_signed_type || lname == "unsigned";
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
        return lower_array_subtype(t, array_it->second);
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
        if (options_.refuse.records) {
            report(t.line, t.column,
                   std::format("--opt record=error: '{}' is a record type", t.name));
        }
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
    node->kind = ir::expr_kind::BIT_CONST;
    node->text = "x";
    return node;
}

ir::expr *lowerer::lower_name(const expr &e)
{
    std::string lname = to_lower(e.text);
    if (!lookup(e.text)) {
        if (lname == "true" || lname == "false") {
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::BIT_CONST;
            node->text = lname == "true" ? "1" : "0";
            return node;
        }
        auto generic = generics_.find(lname);
        if (generic != generics_.end()) {
            // Also passed through verbatim, not folded to its default: it is a real SV
            // 'parameter' (see ir::generic), so a plain reference stays parameterized, not just
            // its width bound (ir::type::width_expr).
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::NAME;
            node->text = generic->second.name;
            return node;
        }
        auto loop_var = loop_vars_.find(lname);
        if (loop_var != loop_vars_.end()) {
            // Unlike a generic, this is folded to a plain literal: the loop is fully unrolled
            // before this is reached, so no identifier remains in the output for it to stay
            // symbolic as (see loop_vars_).
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::INT_CONST;
            node->text = arena_string(std::to_string(loop_var->second));
            return node;
        }
        auto constant = constants_.find(lname);
        if (constant != constants_.end()) {
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::INT_CONST;
            node->text = arena_string(std::to_string(constant->second));
            return node;
        }
        auto literal = enum_literals_.find(lname);
        if (literal != enum_literals_.end()) {
            // Passed through verbatim, not resolved to a number: the emitted SV 'typedef enum'
            // declares this exact name, which reads better than a magic number and keeps SV's
            // type checking on the value.
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::NAME;
            node->text = literal->second;
            return node;
        }
        auto record_const = record_constants_.find(lname);
        if (record_const != record_constants_.end()) {
            return lower_record_aggregate(*record_const->second.aggregate,
                                          record_const->second.type_name);
        }
        report(e.line, e.column,
               std::format("undeclared signal, port, constant, generic, loop variable or "
                           "enumeration literal '{}'",
                           e.text));
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::NAME;
    auto shadow = raw_shadow_.find(lname);
    node->text = shadow != raw_shadow_.end() ? shadow->second : e.text;
    return node;
}

ir::expr *lowerer::lower_bit_literal(const expr &e)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BIT_CONST;
    std::string_view mapped = e.text.size() == 3 ? map_bit_literal(e.text[1]) : "";
    if (e.text.size() == 3) {
        check_nine_value(e, e.text.substr(1, 1));
    }
    if (mapped.empty()) {
        report(e.line, e.column, std::format("invalid std_logic value {}", e.text));
    } else {
        node->text = mapped;
    }
    return node;
}

ir::expr *lowerer::lower_vector_literal(const expr &e)
{
    // e.text is the raw quoted spelling, e.g. "01xZ" (with the quotes);
    // each character is its own std_logic value under the same
    // nine-to-four-value mapping single-char literals use.
    std::string_view content =
        e.text.size() >= 2 ? e.text.substr(1, e.text.size() - 2) : std::string_view{};
    check_nine_value(e, content);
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
    node->kind = ir::expr_kind::BIT_VECTOR_CONST;
    node->text = arena_string(mapped);
    return node;
}

ir::expr *lowerer::lower_binary(const expr &e)
{
    if (e.bop == binary_op::MOD) {
        return lower_mod(e);
    }
    if (e.bop == binary_op::POW) {
        return lower_pow(e);
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BINARY;
    node->bop = map_binary_op(e.bop);
    node->a = integer_operand(*e.a, lower_expr(*e.a));
    node->b = integer_operand(*e.b, lower_expr(*e.b));
    if (e.bop == binary_op::CONCAT || e.bop == binary_op::EQ || e.bop == binary_op::NEQ ||
        e.bop == binary_op::LT || e.bop == binary_op::LTE || e.bop == binary_op::GT ||
        e.bop == binary_op::GTE) {
        node->a = sized(*e.a, node->a);
        node->b = sized(*e.b, node->b);
    }
    return node;
}

// 'mem(addr)' or 'vec(i)': VHDL writes an index as it writes a call.
ir::expr *lowerer::lower_element_read(const expr &e, const ir::type &array_type)
{
    if (e.args.size() != 1) {
        report(e.line, e.column,
               std::format("'{}' needs exactly one index or bit position", e.callee));
        return placeholder();
    }
    auto *base = arena_.make<ir::expr>();
    base->kind = ir::expr_kind::NAME;
    auto shadow = raw_shadow_.find(to_lower(e.callee));
    base->text = shadow != raw_shadow_.end() ? shadow->second : e.callee;
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INDEX;
    node->a = base;
    ir::expr *lowered_index = lower_expr(*e.args[0]);
    node->b = array_type.is_string ? to_zero_based(lowered_index) : lowered_index;
    return node;
}

// A conversion, shift or other function of the VHDL libraries; none for any other name.
std::optional<ir::expr *> lowerer::lower_builtin_call(const expr &e, const std::string &lcallee)
{
    if (lcallee == "unsigned" || lcallee == "std_logic_vector" || lcallee == "std_ulogic_vector" ||
        lcallee == "bit_vector" || lcallee == "std_logic" || lcallee == "std_ulogic" ||
        lcallee == "to_stdulogic" || lcallee == "to_stdulogicvector" ||
        lcallee == "to_stdlogicvector" || lcallee == "to_bit" || lcallee == "to_bitvector") {
        if (e.args.size() != 1) {
            report(e.line, e.column, std::format("'{}' expects exactly one argument", e.callee));
            return placeholder();
        }
        return lower_expr(*e.args[0]); // a transparent reinterpretation, nothing to emit
    }
    if ((lcallee == "to_unsigned" || lcallee == "to_signed") && e.args.size() == 2) {
        return lower_to_vector(e, lcallee == "to_signed");
    }
    if (lcallee == "boolean" && e.args.size() == 1) {
        return lower_expr(*e.args[0]); // a comparison is already one bit in SV
    }
    if (lcallee == "signed") {
        if (e.args.size() != 1) {
            report(e.line, e.column, std::format("'{}' expects exactly one argument", e.callee));
            return placeholder();
        }
        // Unlike unsigned(..), this is not a no-op: an undeclared-signed SV value already
        // behaves as unsigned, so numeric_std's signed semantics (sign-extension, signed
        // comparison, ...) need an explicit $signed().
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::SIGNED_CAST;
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
        node->kind = ir::expr_kind::BINARY;
        // shift_left is always logical (fills with '0'). shift_right emits '>>>', which SV
        // treats as arithmetic only for a $signed(..) operand and logical otherwise, which is
        // exactly shift_right's signed/unsigned split, so no separate op is needed.
        node->bop = lcallee == "shift_left" ? ir::binary_op::SHL : ir::binary_op::SHR;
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
    return std::nullopt;
}

ir::expr *lowerer::lower_call(const expr &e)
{
    std::string lcallee = to_lower(e.callee);
    // A call-shaped name that is a declared array signal is an element read, 'mem(addr)'.
    // On a plain vector (array_depth 0) it is 'vec(i)', e.g. a for-generate loop variable.
    // VHDL has no separate index syntax, so this is checked before the builtin names.
    const ir::type *array_type = lookup(e.callee);
    // A 'string' is always indexable too (its own `width` is
    // meaningless, see lower_subtype), the same exception the
    // assignment-target side (lower_target_selector) takes.
    bool is_vector_bit_select =
        array_type && array_type->array_depth <= 0 && array_type->enum_type_name.empty() &&
        array_type->record_type_name.empty() &&
        (array_type->width > 1 || array_type->is_vector || array_type->is_string);
    if (array_type && (array_type->array_depth > 0 || is_vector_bit_select)) {
        return lower_element_read(e, *array_type);
    }
    if (std::optional<ir::expr *> built = lower_builtin_call(e, lcallee)) {
        return *built;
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
        node->kind = ir::expr_kind::CALL;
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
    report(e.line, e.column, std::format("unknown function '{}' (no rule for it yet)", e.callee));
    return placeholder();
}

ir::expr *lowerer::lower_attribute(const expr &e)
{
    // 'length/'low/'high on the unconstrained parameter being specialized
    // (lower_function_specialization) resolve against its now-known width, using the same "0 to
    // width-1" indexing used for every vector (see is_vector_family_type_name).
    if (is_unconstrained_param_name(to_lower(e.text))) {
        std::string lattr = to_lower(e.callee);
        int width = unconstrained_width();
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
            node->kind = ir::expr_kind::INT_CONST;
            node->text = arena_string(std::to_string(*value));
            return node;
        }
    }
    if (ir::expr *bound = lower_bound_attribute(e)) {
        return bound;
    }
    report(e.line, e.column,
           std::format("'{}' isn't supported on this: only a clock-edge condition's 'event, "
                       "and 'length/'left/'right/'high/'low of a vector of fixed width",
                       e.callee));
    return placeholder();
}

ir::expr *lowerer::lower_indexed(const expr &e)
{
    std::optional<ir::type> element = prefix_type(e);
    if (!element) {
        report(e.line, e.column,
               "only a vector, array, or a field or element that is one can be indexed");
        return placeholder();
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INDEX;
    node->a = lower_expr(*e.a);
    ir::expr *index = lower_expr(*e.args[0]);
    std::optional<ir::type> indexed = prefix_type(*e.a);
    node->b = indexed && indexed->is_string ? to_zero_based(index) : index;
    return node;
}

ir::expr *lowerer::lower_field(const expr &e)
{
    std::optional<ir::type> base_type = prefix_type(*e.a);
    std::string_view base_name = e.a->kind == expr_kind::NAME ? e.a->text : "this prefix";
    if (!base_type || base_type->record_type_name.empty() || base_type->array_depth > 0) {
        report(e.line, e.column, std::format("'{}' is not a record: it has no fields", base_name));
        return placeholder();
    }
    if (!prefix_type(e)) {
        report(e.line, e.column,
               std::format("record type '{}' has no field '{}'",
                           record_types_.at(to_lower(base_type->record_type_name)).name, e.text));
        return placeholder();
    }
    if (auto copy = raw_shadow_.find(field_path(e)); copy != raw_shadow_.end()) {
        return name_node(copy->second);
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::FIELD;
    node->a = lower_expr(*e.a);
    node->text = field_spelling(base_type->record_type_name, e.text);
    return node;
}

ir::expr *lowerer::lower_expr(const expr &e)
{
    switch (e.kind) {
    case expr_kind::NAME:
        return lower_name(e);
    case expr_kind::BIT_LITERAL:
        return lower_bit_literal(e);
    case expr_kind::INT_LITERAL: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::INT_CONST;
        node->text = e.text; // VHDL and SV both allow underscores: a direct passthrough works
        return node;
    }
    case expr_kind::VECTOR_LITERAL:
        return lower_vector_literal(e);
    case expr_kind::OTHERS_FILL: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::FILL;
        node->a = lower_expr(*e.a);
        if (node->a->kind != ir::expr_kind::BIT_CONST) {
            report(e.line, e.column,
                   "a non-constant (others => ..) fill value is not supported yet");
        }
        return node;
    }
    case expr_kind::UNARY: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::UNARY;
        switch (e.uop) {
        case unary_op::LOGICAL_NOT:
            node->uop = ir::unary_op::LOGICAL_NOT;
            break;
        case unary_op::NEGATE:
            node->uop = ir::unary_op::NEGATE;
            break;
        }
        node->a = integer_operand(*e.a, lower_expr(*e.a));
        return node;
    }
    case expr_kind::BINARY:
        return lower_binary(e);
    case expr_kind::CALL:
        return lower_call(e);
    case expr_kind::ATTRIBUTE:
        return lower_attribute(e);
    case expr_kind::COND: {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::COND;
        node->a = lower_expr(*e.a);
        node->b = lower_expr(*e.b);
        node->c = e.c ? lower_expr(*e.c) : placeholder(); // e.c is null only after a parse error
        return node;
    }
    case expr_kind::INDEXED:
        return lower_indexed(e);
    case expr_kind::FIELD:
        return lower_field(e);
    case expr_kind::ARRAY_AGGREGATE:
        // Only built by parse_initial_value for a signal's ':=' default. lower_block_contents'
        // signal loop consumes it directly (lower_array_initial_value), never through this general
        // expression lowerer.
        report(e.line, e.column,
               "a parenthesized element list ('(v0, v1, ..)') is only supported as a memory "
               "signal's own initial value, not here");
        return placeholder();
    case expr_kind::RECORD_AGGREGATE:
        return lower_record_aggregate(e);
    case expr_kind::OTHERS_CHOICE:
        break; // only ever a key inside an aggregate
    case expr_kind::SLICE_READ:
        return lower_slice_read(e);
    }
    return placeholder(); // unreachable
}

// VHDL 'mod' takes the sign of the *right* operand; SV's "%" matches 'rem' (left operand's sign).
// ((a % b) + b) % b is exact only with infinite precision and overflows on inputs needing no fix
// (caught by `make equiv`). Adding b only when a correction is needed keeps |r + b| < |b|.
ir::expr *lowerer::lower_record_aggregate(const expr &e, std::string_view record_name)
{
    auto field_of = [](const record_info &record, const std::string &lname) {
        auto it = std::find_if(record.fields.begin(), record.fields.end(),
                               [&](const auto &field) { return std::get<0>(field) == lname; });
        return it == record.fields.end() ? nullptr : &*it;
    };
    // Where the context doesn't name the type, take the record that has exactly these fields.
    const record_info *record = nullptr;
    std::string_view found_name = record_name; // which record, for output without record types
    if (auto it = record_types_.find(to_lower(record_name)); it != record_types_.end()) {
        record = &it->second;
    } else {
        for (const auto &[type_name, candidate] : record_types_) {
            if (candidate.fields.size() != e.field_names.size() ||
                !std::all_of(e.field_names.begin(), e.field_names.end(), [&](std::string_view n) {
                    return field_of(candidate, to_lower(n));
                })) {
                continue;
            }
            if (!record) {
                record = &candidate;
                found_name = arena_string(type_name);
            } else if (!same_field_types(*record, candidate)) {
                report(e.line, e.column,
                       std::format("this record value fits both '{}' and '{}', whose fields "
                                   "differ in type, and nothing here names one",
                                   record->name, candidate.name));
            } else if (!same_field_order(*record, candidate)) {
                found_name = {}; // unknown: Verilog output refuses it, SV names the fields
            }
        }
    }
    std::vector<ir::expr *> values;
    std::vector<std::string_view> names(e.field_names.begin(), e.field_names.end());
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        const auto *field =
            record && i < names.size() ? field_of(*record, to_lower(names[i])) : nullptr;
        if (field) {
            names[i] = std::get<1>(*field);
            values.push_back(lower_expr_as(*e.args[i], std::get<2>(*field)));
        } else {
            values.push_back(lower_expr(*e.args[i]));
        }
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::RECORD_CONSTRUCT;
    node->text = found_name;
    node->args = hb::common::make_array<ir::expr *>(arena_, values);
    node->field_names = hb::common::make_array<std::string_view>(arena_, names);
    return node;
}

// A constant-bounded slice read, e.g. 'd(hi downto lo)' as a call argument: both bounds are folded
// with fold_bound_expr. Only a plain vector-family name (never an enum, record, memory or 'string')
// is accepted as the base.
ir::expr *lowerer::lower_slice_read(const expr &e)
{
    std::optional<ir::type> t = prefix_type(*e.a);
    std::string_view base_name = e.a->kind == expr_kind::NAME ? e.a->text : "this prefix";
    if (!t) {
        report(e.line, e.column, std::format("undeclared signal or port '{}'", base_name));
        return placeholder();
    }
    // SV has no slice of a slice.
    if (!t->enum_type_name.empty() || !t->record_type_name.empty() || t->array_depth > 0 ||
        t->is_string || e.a->kind == expr_kind::SLICE_READ) {
        report(e.line, e.column, std::format("'{}' can't be sliced", base_name));
        return placeholder();
    }
    // With a generic that has no value the bounds can't be folded, and needn't be.
    bool unvalued = !unvalued_generic_in(*e.b).empty() || !unvalued_generic_in(*e.c).empty() ||
                    ((depends_on_generic(*e.b) || depends_on_generic(*e.c)) &&
                     (!fold_const_expr(*e.b, constant_scope(), eval_context()) ||
                      !fold_const_expr(*e.c, constant_scope(), eval_context())));
    std::optional<int> first = unvalued ? std::optional<int>(0) : fold_bound_expr(*e.b);
    std::optional<int> second = unvalued ? std::optional<int>(0) : fold_bound_expr(*e.c);
    if (!first || !second) {
        return placeholder();
    }
    int hi = e.slice_ascending ? *second : *first;
    int lo = e.slice_ascending ? *first : *second;
    if (hi < lo && !depends_on_generic(*e.b) && !depends_on_generic(*e.c)) {
        report(e.line, e.column,
               std::format("'{} {} {}' is a null or reversed slice range", *first,
                           e.slice_ascending ? "to" : "downto", *second));
        return placeholder();
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::SLICE;
    node->a = lower_expr(*e.a);
    node->slice_hi = hi;
    node->slice_lo = lo;
    if (depends_on_generic(*e.b) || depends_on_generic(*e.c)) {
        node->slice_hi_expr = lower_expr(e.slice_ascending ? *e.c : *e.b);
        node->slice_lo_expr = lower_expr(e.slice_ascending ? *e.b : *e.c);
    }
    // VHDL keeps a slice of 'signed' signed; an SV part-select is always unsigned.
    if (t->is_signed) {
        auto *cast = arena_.make<ir::expr>();
        cast->kind = ir::expr_kind::SIGNED_CAST;
        cast->a = node;
        return cast;
    }
    return node;
}

// '**' lowers only when both sides fold at conversion time to a literal, constant, generic or
// unrolled loop variable (the same fold_scope lower_if_generate uses). There is no synthesizable SV
// operator for a general runtime power.
ir::expr *lowerer::lower_pow(const expr &e)
{
    if (depends_on_generic(e)) {
        auto *power = arena_.make<ir::expr>();
        power->kind = ir::expr_kind::BINARY;
        power->bop = ir::binary_op::POW;
        power->a = integer_operand(*e.a, lower_expr(*e.a));
        power->b = integer_operand(*e.b, lower_expr(*e.b));
        return power;
    }
    std::optional<long long> folded = fold_const_expr(e, constant_scope(), eval_context());
    if (!folded) {
        report(e.line, e.column,
               "'**' must fold, at conversion time, to a literal, constant, generic or loop "
               "variable on both sides (general runtime exponentiation has no synthesizable "
               "SV equivalent)");
        return placeholder();
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INT_CONST;
    node->text = arena_string(std::to_string(*folded));
    return node;
}

ir::expr *lowerer::lower_mod(const expr &e)
{
    ir::expr *a = integer_operand(*e.a, lower_expr(*e.a));
    ir::expr *b = integer_operand(*e.b, lower_expr(*e.b));

    auto zero = [&] {
        auto *z = arena_.make<ir::expr>();
        z->kind = ir::expr_kind::INT_CONST;
        z->text = "0";
        return z;
    };

    auto *r = arena_.make<ir::expr>();
    r->kind = ir::expr_kind::BINARY;
    r->bop = ir::binary_op::REM;
    r->a = a;
    r->b = b;

    auto *r_nonzero = arena_.make<ir::expr>();
    r_nonzero->kind = ir::expr_kind::BINARY;
    r_nonzero->bop = ir::binary_op::NEQ;
    r_nonzero->a = r;
    r_nonzero->b = zero();

    auto *r_negative = arena_.make<ir::expr>();
    r_negative->kind = ir::expr_kind::BINARY;
    r_negative->bop = ir::binary_op::LT;
    r_negative->a = r;
    r_negative->b = zero();

    auto *b_negative = arena_.make<ir::expr>();
    b_negative->kind = ir::expr_kind::BINARY;
    b_negative->bop = ir::binary_op::LT;
    b_negative->a = b;
    b_negative->b = zero();

    auto *signs_differ = arena_.make<ir::expr>();
    signs_differ->kind = ir::expr_kind::BINARY;
    signs_differ->bop = ir::binary_op::LOGICAL_XOR;
    signs_differ->a = r_negative;
    signs_differ->b = b_negative;

    auto *needs_correction = arena_.make<ir::expr>();
    needs_correction->kind = ir::expr_kind::BINARY;
    needs_correction->bop = ir::binary_op::LOGICAL_AND;
    needs_correction->a = r_nonzero;
    needs_correction->b = signs_differ;

    auto *r_plus_b = arena_.make<ir::expr>();
    r_plus_b->kind = ir::expr_kind::BINARY;
    r_plus_b->bop = ir::binary_op::ADD;
    r_plus_b->a = r;
    r_plus_b->b = b;

    auto *result = arena_.make<ir::expr>();
    result->kind = ir::expr_kind::COND;
    result->a = needs_correction;
    result->b = r_plus_b;
    result->c = r;
    return result;
}

// Finds the width and effective signedness of `e`, for 'resize'. Only a bare name, optionally
// wrapped in one unsigned(..)/signed(..) cast (by far the common case), is supported; nullopt means
// "don't know" and the caller reports an error.
std::optional<lowerer::operand_info> lowerer::resolve_operand_info(const expr &e)
{
    if (e.kind == expr_kind::NAME) {
        const ir::type *t = lookup(e.text);
        if (!t || !t->enum_type_name.empty() || !t->width_expr.empty()) {
            // An enum is never a valid numeric operand, nor is a generic-dependent width:
            // resize/rotate/abs bake a sign-bit index into the output, so need a fixed width
            // (see resolve_vector_width).
            return std::nullopt;
        }
        return operand_info{t->width, t->is_signed, t->low};
    }
    if (e.kind == expr_kind::FIELD || e.kind == expr_kind::INDEXED ||
        e.kind == expr_kind::SLICE_READ ||
        (e.kind == expr_kind::CALL && lookup(e.callee) != nullptr)) {
        // Same restrictions as a plain name above.
        std::optional<ir::type> t = prefix_type(e);
        if (!t || !t->enum_type_name.empty() || !t->record_type_name.empty() ||
            !t->width_expr.empty() || t->array_depth > 0) {
            return std::nullopt;
        }
        return operand_info{t->width, t->is_signed, t->low};
    }
    if (e.kind == expr_kind::CALL) {
        if (e.args.size() != 1) {
            return std::nullopt;
        }
        std::string lcallee = to_lower(e.callee);
        std::optional<operand_info> inner = resolve_operand_info(*e.args[0]);
        if (!inner) {
            return std::nullopt;
        }
        if (lcallee == "unsigned") {
            return operand_info{inner->width, false, inner->low};
        }
        if (lcallee == "signed") {
            return operand_info{inner->width, true, inner->low};
        }
    }
    return std::nullopt;
}

std::optional<int> lowerer::operand_width(const expr &e)
{
    std::optional<operand_info> info = resolve_operand_info(e);
    return info ? std::optional<int>(info->width) : std::nullopt;
}

std::optional<int> lowerer::binary_width(const expr &e)
{
    if (e.bop == binary_op::EQ || e.bop == binary_op::NEQ || e.bop == binary_op::LT ||
        e.bop == binary_op::LTE || e.bop == binary_op::GT || e.bop == binary_op::GTE) {
        return 1;
    }
    std::optional<int> a = expression_width(*e.a);
    std::optional<int> b = expression_width(*e.b);
    if (e.bop == binary_op::CONCAT) {
        return a && b ? std::optional<int>(*a + *b) : std::nullopt;
    }
    // A vector combined with a scalar or an integer keeps the vector's width, which a product
    // doubles: numeric_std makes the number a vector of that width first.
    bool is_left = is_vector_value(*e.a);
    if (is_left != is_vector_value(*e.b)) {
        std::optional<int> vector = is_left ? a : b;
        return e.bop == binary_op::MUL && vector ? std::optional<int>(2 * *vector) : vector;
    }
    if (e.bop == binary_op::MUL) {
        return a && b ? std::optional<int>(*a + *b) : std::nullopt;
    }
    if (a && b) {
        return std::max(*a, *b);
    }
    return a ? a : b;
}

std::optional<int> lowerer::call_width(const expr &e)
{
    std::string lcallee = to_lower(e.callee);
    if ((lcallee == "to_unsigned" || lcallee == "to_signed" || lcallee == "resize") &&
        e.args.size() == 2) {
        std::optional<long long> size =
            fold_const_expr(*e.args[1], constant_scope(), eval_context());
        return size && !depends_on_generic(*e.args[1]) ? std::optional<int>(static_cast<int>(*size))
                                                       : std::nullopt;
    }
    if (auto it = unconstrained_functions_.find(lcallee); it != unconstrained_functions_.end()) {
        // As wide as its first unconstrained argument, if it has one.
        const function_decl &f = *it->second;
        for (std::size_t i = 0; i < f.params.size() && i < e.args.size(); ++i) {
            if (is_vector_family_type_name(to_lower(f.params[i].type.name)) &&
                !f.params[i].type.has_constant_range) {
                return expression_width(*e.args[i]);
            }
        }
        // With none, as wide as the variable it returns, given the integer arguments.
        constant_table scalars;
        for (std::size_t i = 0; i < f.params.size() && i < e.args.size(); ++i) {
            if (std::optional<long long> value =
                    fold_const_expr(*e.args[i], constant_scope(), eval_context())) {
                scalars[to_lower(f.params[i].name)] = *value;
            }
        }
        return returned_width(f, scalars);
    }
    if (auto fn = functions_.find(lcallee); fn != functions_.end()) {
        const ir::type &t = fn->second.return_type;
        return t.width_expr.empty() ? std::optional<int>(t.width) : std::nullopt;
    }
    if (!lookup(e.callee) && !e.args.empty()) {
        return expression_width(*e.args[0]); // a conversion, shift or rotate
    }
    return operand_width(e);
}

// The width of any expression whose value is a bit or vector, when it is fixed.
std::optional<int> lowerer::expression_width(const expr &e)
{
    switch (e.kind) {
    case expr_kind::BIT_LITERAL:
        return 1;
    case expr_kind::VECTOR_LITERAL:
        return static_cast<int>(e.text.size()) - 2;
    case expr_kind::UNARY:
        return expression_width(*e.a);
    case expr_kind::COND:
        return expression_width(*e.b);
    case expr_kind::BINARY:
        return binary_width(e);
    case expr_kind::CALL:
        return call_width(e);
    default:
        break;
    }
    return operand_width(e);
}

// Whether `e` is a numeric_std vector (or bits), as opposed to a VHDL integer.
bool lowerer::is_vector_value(const expr &e)
{
    switch (e.kind) {
    case expr_kind::VECTOR_LITERAL:
    case expr_kind::SLICE_READ:
        return true;
    case expr_kind::UNARY:
        return is_vector_value(*e.a);
    case expr_kind::BINARY:
        return e.bop == binary_op::CONCAT || is_vector_value(*e.a) || is_vector_value(*e.b);
    case expr_kind::CALL: {
        std::string lcallee = to_lower(e.callee);
        if (lcallee == "unsigned" || lcallee == "signed" || lcallee == "resize" ||
            lcallee == "to_unsigned" || lcallee == "to_signed" || lcallee == "std_logic_vector" ||
            lcallee == "std_ulogic_vector" || lcallee.starts_with("shift_") ||
            lcallee.starts_with("rotate_")) {
            return true;
        }
        if (auto fn = functions_.find(lcallee); fn != functions_.end()) {
            return fn->second.return_type.is_vector;
        }
        if (auto it = unconstrained_functions_.find(lcallee);
            it != unconstrained_functions_.end()) {
            return is_vector_family_type_name(to_lower(it->second->return_type.name));
        }
        break;
    }
    default:
        break;
    }
    std::optional<ir::type> t = prefix_type(e);
    return t && t->is_vector && t->array_depth == 0;
}

// Vector arithmetic wraps at its operands' width. SV only does that when the context is the same
// width, so where the context is its own (a concatenation, comparison or index) it is cast.
ir::expr *lowerer::sized(const expr &e, ir::expr *lowered)
{
    const expr *value = &e;
    while (value->kind == expr_kind::CALL && value->args.size() == 1) {
        std::string lcallee = to_lower(value->callee);
        if (lcallee != "unsigned" && lcallee != "signed" && lcallee != "std_logic_vector" &&
            lcallee != "std_ulogic_vector") {
            break;
        }
        value = value->args[0];
    }
    bool negated = value->kind == expr_kind::UNARY && value->uop == unary_op::NEGATE;
    bool arithmetic = value->kind == expr_kind::BINARY &&
                      (value->bop == binary_op::ADD || value->bop == binary_op::SUB ||
                       value->bop == binary_op::MUL);
    if ((!negated && !arithmetic) || !is_vector_value(*value)) {
        return lowered;
    }
    ir::expr *size = nullptr;
    if (std::optional<int> width = expression_width(*value)) {
        size = int_literal(*width);
    } else if (std::optional<ir::type> t = symbolic_type(*value)) {
        size = symbolic_bound(*t, "length");
    }
    if (!size) {
        report(e.line, e.column,
               "the width this arithmetic wraps at can't be told here; assign it to a signal "
               "first");
        return lowered;
    }
    auto cast = [&](ir::expr *operand) {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::SIZE_CAST;
        if (size->kind == ir::expr_kind::INT_CONST) {
            node->text = size->text;
        } else {
            node->b = size;
        }
        node->a = operand;
        return node;
    };
    ir::expr *inner = lowered->kind == ir::expr_kind::SIGNED_CAST ? lowered->a : lowered;
    if (arithmetic && value->bop == binary_op::MUL && inner->kind == ir::expr_kind::BINARY) {
        // A cast would cut the operands' product short, so widen them first.
        inner->a = cast(inner->a);
        inner->b = cast(inner->b);
    }
    ir::expr *result = cast(inner);
    if (lowered->kind != ir::expr_kind::SIGNED_CAST) {
        return result;
    }
    auto *again = arena_.make<ir::expr>();
    again->kind = ir::expr_kind::SIGNED_CAST;
    again->a = result;
    return again;
}

bool lowerer::is_signed_value(const expr &e)
{
    if (e.kind == expr_kind::BINARY) {
        return is_signed_value(*e.a);
    }
    if (e.kind == expr_kind::CALL && e.args.size() == 1) {
        std::string lcallee = to_lower(e.callee);
        if (lcallee == "signed" || lcallee == "unsigned") {
            return lcallee == "signed";
        }
    }
    std::optional<ir::type> t = prefix_type(e);
    return t && t->is_signed;
}

// resize as SV's size cast. A product's operands are widened first (a cast would cut it short);
// a signed value may only grow, which elaboration checks.
ir::expr *lowerer::lower_cast_resize(const expr &argument, const expr &width, const expr *product)
{
    ir::expr *size = lower_expr(width);
    bool is_signed = is_signed_value(argument);
    auto cast = [&](ir::expr *value) {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::SIZE_CAST;
        node->b = size;
        node->a = value;
        return node;
    };
    auto bits = [&](ir::expr *value) {
        std::vector<ir::expr *> object{value};
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::CALL;
        node->text = "$bits";
        node->args = hb::common::make_array<ir::expr *>(arena_, object);
        return node;
    };
    ir::expr *needed = nullptr;
    ir::expr *result = nullptr;
    if (product) {
        ir::expr *a = lower_expr(*product->a);
        ir::expr *b = lower_expr(*product->b);
        needed = binary_node(ir::binary_op::ADD, bits(a), bits(b));
        result = binary_node(ir::binary_op::MUL, cast(a), cast(b));
    } else {
        ir::expr *lowered = lower_expr(argument);
        needed = bits(lowered);
        result = cast(lowered);
    }
    if (is_signed) {
        region_->width_checks.push_back(binary_node(ir::binary_op::GTE, size, needed));
    }
    return result;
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
    const expr *value = e.args[0];
    while (value->kind == expr_kind::CALL && value->args.size() == 1 &&
           (to_lower(value->callee) == "signed" || to_lower(value->callee) == "unsigned")) {
        value = value->args[0];
    }
    bool product = value->kind == expr_kind::BINARY && value->bop == binary_op::MUL;
    if (product || depends_on_generic(*e.args[1])) {
        return lower_cast_resize(*e.args[0], *e.args[1], product ? value : nullptr);
    }
    std::optional<long long> requested =
        depends_on_generic(*e.args[1])
            ? std::nullopt
            : fold_const_expr(*e.args[1], constant_scope(), eval_context());
    if (!requested || *requested < 1) {
        report(e.args[1]->line, e.args[1]->column,
               "'resize''s width argument must be a positive constant that doesn't depend on a "
               "generic");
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
    int new_width = static_cast<int>(*requested);
    int old_width = info->width;
    bool is_signed = info->is_signed;
    ir::expr *arg = lower_expr(*e.args[0]);

    if (new_width == old_width) {
        return arg;
    }
    if (new_width > old_width) {
        int pad = new_width - old_width;
        ir::expr *pad_bit = nullptr;
        if (is_signed) {
            ir::expr *sign_bit =
                bit_range(arg, info->low + old_width - 1, info->low + old_width - 1);
            pad_bit = sign_bit;
        } else {
            auto *zero = arena_.make<ir::expr>();
            zero->kind = ir::expr_kind::BIT_CONST;
            zero->text = "0";
            pad_bit = zero;
        }
        auto *rep = arena_.make<ir::expr>();
        rep->kind = ir::expr_kind::REPLICATE;
        rep->a = pad_bit;
        rep->replicate_count = pad;

        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::BINARY;
        node->bop = ir::binary_op::CONCAT;
        node->a = rep;
        node->b = arg;
        return node;
    }

    // Truncating. For unsigned, keep the low new_width bits. For signed, numeric_std's resize keeps
    // the *original* sign bit plus the low new_width-1 bits, not simply the low new_width bits
    // (which could change the sign).
    if (!is_signed || new_width == 1) {
        return bit_range(arg, info->low + (is_signed ? old_width - 1 : new_width - 1),
                         info->low + (is_signed ? old_width - 1 : 0));
    }
    ir::expr *sign_bit = bit_range(arg, info->low + old_width - 1, info->low + old_width - 1);

    ir::expr *low_bits = bit_range(arg, info->low + new_width - 2, info->low);

    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BINARY;
    node->bop = ir::binary_op::CONCAT;
    node->a = sign_bit;
    node->b = low_bits;
    return node;
}

// numeric_std's abs is only defined for SIGNED. It needs a known width, hence the same
// name-or-cast-of-a-name requirement as resize. Built as 'sign_bit ? -arg : arg': SV treats the
// 1-bit sign slice directly as a boolean condition.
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

    int top = info->low + info->width - 1;
    ir::expr *sign_bit = bit_range(arg, top, top);

    auto *negated = arena_.make<ir::expr>();
    negated->kind = ir::expr_kind::UNARY;
    negated->uop = ir::unary_op::NEGATE;
    negated->a = arg;

    auto *result = arena_.make<ir::expr>();
    result->kind = ir::expr_kind::COND;
    result->a = sign_bit;
    result->b = negated;
    result->c = arg;
    return result;
}

// A rotate by a run-time count: two shifts, the count taken modulo the width.
ir::expr *lowerer::lower_variable_rotate(const expr &e, bool is_left, const operand_info &info)
{
    if (info.is_signed) {
        report(e.line, e.column,
               std::format("'{}' of a signed value by a variable count isn't supported yet",
                           e.callee));
        return placeholder();
    }
    auto binary = [this](ir::binary_op op, ir::expr *a, ir::expr *b) {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::BINARY;
        node->bop = op;
        node->a = a;
        node->b = b;
        return node;
    };
    ir::expr *value = lower_expr(*e.args[0]);
    ir::expr *width = int_literal(info.width);
    ir::expr *count = binary(ir::binary_op::REM, lower_expr(*e.args[1]), width);
    ir::expr *back = binary(ir::binary_op::SUB, width, count);
    auto *out = arena_.make<ir::expr>();
    out->kind = ir::expr_kind::SIZE_CAST;
    out->text = arena_string(std::to_string(info.width));
    out->a = binary(ir::binary_op::LOGICAL_OR,
                    binary(is_left ? ir::binary_op::SHL : ir::binary_op::SHR, value, count),
                    binary(is_left ? ir::binary_op::SHR : ir::binary_op::SHL, value, back));
    return out;
}

// numeric_std's rotate_left/rotate_right. SV has no rotate operator, so the result is built from
// slice/concat, which needs the rotate amount to be a constant now (unlike shift_left/shift_right,
// which accept any count expression).
ir::expr *lowerer::lower_rotate(const expr &e, bool is_left)
{
    if (e.args.size() != 2) {
        report(e.line, e.column,
               std::format("'{}' expects exactly two arguments: a value and a rotate count",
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
    std::optional<long long> count =
        depends_on_generic(*e.args[1])
            ? std::nullopt
            : fold_const_expr(*e.args[1], constant_scope(), eval_context());
    if (!count) {
        return lower_variable_rotate(e, is_left, *info);
    }
    int amount = static_cast<int>(*count % width);
    if (amount < 0) {
        amount += width; // defensive: COUNT is NATURAL, so this shouldn't happen
    }
    ir::expr *arg = lower_expr(*e.args[0]);
    if (amount == 0) {
        return arg;
    }
    // rotate_left by n: arg's low (width-n) bits become the new high bits, and its top n bits
    // become the new low bits. rotate_right by n is the same with the boundary at n. Either way the
    // concat is {new high bits, new low bits}.
    int boundary = is_left ? width - amount : amount;

    ir::expr *new_high_bits = bit_range(arg, info->low + boundary - 1, info->low);

    ir::expr *new_low_bits = bit_range(arg, info->low + width - 1, info->low + boundary);

    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BINARY;
    node->bop = ir::binary_op::CONCAT;
    node->a = new_high_bits;
    node->b = new_low_bits;
    return node;
}

// numeric_std's 'to_integer', only of an 'unsigned(..)' or 'signed(..)' cast (real RTL's shape).
// to_integer(unsigned(x)) is just x (its bits already are the index value); to_integer(signed(x))
// becomes '$signed(x)'. Anything else is an error.
ir::expr *lowerer::lower_to_vector(const expr &e, bool is_signed)
{
    const expr &width = *e.args[1];
    std::string text;
    ir::expr *expression = nullptr;
    if (depends_on_generic(width)) {
        if (width.kind == expr_kind::NAME) {
            text = width.text;
        } else {
            expression = lower_expr(width);
        }
    } else {
        std::optional<long long> value = fold_const_expr(width, constant_scope(), eval_context());
        if (!value) {
            // e.g. 'ctrl.cnt'length', which is known from the declaration alone
            ir::expr *lowered = lower_expr(width);
            if (lowered->kind != ir::expr_kind::INT_CONST) {
                report(width.line, width.column, "this width must be known at conversion time");
                return placeholder();
            }
            text = lowered->text;
        } else if (*value < 1) {
            report(width.line, width.column, "a vector's width must be at least 1");
            return placeholder();
        } else {
            text = std::to_string(*value);
        }
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::SIZE_CAST;
    node->text = arena_string(text);
    node->b = expression;
    node->a = lower_expr(*e.args[0]);
    if (!is_signed) {
        return node;
    }
    auto *cast = arena_.make<ir::expr>();
    cast->kind = ir::expr_kind::SIGNED_CAST;
    cast->a = node;
    return cast;
}

ir::expr *lowerer::binary_node(ir::binary_op op, ir::expr *a, ir::expr *b)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BINARY;
    node->bop = op;
    node->a = a;
    node->b = b;
    return node;
}

ir::expr *lowerer::name_node(std::string_view text)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::NAME;
    node->text = text;
    return node;
}

// The bounds of a type a generic sizes, as expressions.
ir::expr *lowerer::symbolic_bound(const ir::type &t, const std::string &attribute)
{
    ir::expr *high = nullptr;
    ir::expr *low = nullptr;
    bool descending = true;
    if (t.array_depth > 0) {
        if (!t.array_left_expr) {
            return nullptr;
        }
        descending = t.array_descending;
        high = ir::shared(descending ? t.array_left_expr : t.array_right_expr);
        low = ir::shared(descending ? t.array_right_expr : t.array_left_expr);
    } else if (t.width_hi_expr) {
        high = ir::shared(t.width_hi_expr);
        low = ir::shared(t.width_lo_expr);
    } else if (!t.width_expr.empty()) {
        high = name_node(t.width_expr);
        low = int_literal(t.low);
    } else {
        return nullptr;
    }
    if (attribute == "length") {
        return binary_node(ir::binary_op::ADD, binary_node(ir::binary_op::SUB, high, low),
                           int_literal(1));
    }
    if (attribute == "high" || attribute == "low") {
        return attribute == "high" ? high : low;
    }
    if (attribute == "left" || attribute == "right") {
        return (attribute == "left") == descending ? high : low;
    }
    return nullptr;
}

ir::expr *lowerer::lower_bound_attribute(const expr &e)
{
    std::optional<long long> value;
    if (e.a) {
        std::optional<ir::type> t = prefix_type(*e.a);
        value = t ? type_bound(*t, to_lower(e.callee)) : std::nullopt;
    } else {
        value = eval_context().bounds(to_lower(e.text), to_lower(e.callee));
    }
    if (!value) {
        std::optional<ir::type> t;
        if (e.a) {
            t = prefix_type(*e.a);
        } else if (const ir::type *symbol = find_symbol(to_lower(e.text))) {
            t = *symbol;
        }
        return t ? symbolic_bound(*t, to_lower(e.callee)) : nullptr;
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INT_CONST;
    node->text = arena_string(std::to_string(*value));
    return node;
}

// Whether VHDL types 'e' as 'signed' (true), 'unsigned' (false) or neither.
std::optional<bool> lowerer::numeric_signedness(const expr &e)
{
    if (e.kind == expr_kind::UNARY) {
        return numeric_signedness(*e.a);
    }
    if (e.kind == expr_kind::BINARY) {
        std::optional<bool> left = numeric_signedness(*e.a);
        return left ? left : numeric_signedness(*e.b);
    }
    if (e.kind == expr_kind::CALL) {
        std::string callee = to_lower(e.callee);
        if (callee == "unsigned" || callee == "to_unsigned") {
            return false;
        }
        if (callee == "signed" || callee == "to_signed") {
            return true;
        }
        if (!e.args.empty() &&
            (callee == "resize" || callee.starts_with("shift_") || callee.starts_with("rotate_"))) {
            return numeric_signedness(*e.args[0]);
        }
    }
    std::optional<ir::type> t = prefix_type(e);
    if (t && t->is_numeric && t->array_depth == 0) {
        return t->is_signed;
    }
    return std::nullopt;
}

// VHDL integers are 32-bit and signed. As an operand, a vector 'to_integer' passed through
// would wrap at its own width or make the whole SV expression unsigned.
ir::expr *lowerer::integer_operand(const expr &e, ir::expr *lowered)
{
    if (e.kind != expr_kind::CALL || to_lower(e.callee) != "to_integer") {
        return lowered;
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::SIZE_CAST;
    node->text = "int";
    node->a = lowered;
    return node;
}

ir::expr *lowerer::lower_to_integer(const expr &e)
{
    if (e.args.size() != 1) {
        report(e.line, e.column, "'to_integer' expects exactly one argument");
        return placeholder();
    }
    const expr &arg = *e.args[0];
    if (arg.kind == expr_kind::CALL && arg.args.size() == 1) {
        std::string inner = to_lower(arg.callee);
        if (inner == "unsigned") {
            return sized(*arg.args[0], lower_expr(*arg.args[0]));
        }
        if (inner == "signed") {
            auto *node = arena_.make<ir::expr>();
            node->kind = ir::expr_kind::SIGNED_CAST;
            node->a = lower_expr(*arg.args[0]);
            return node;
        }
    }
    // A 'std_logic_vector' isn't allowed here by VHDL, so the declared type has to say.
    std::optional<bool> numeric = numeric_signedness(arg);
    bool expression = arg.kind == expr_kind::BINARY || arg.kind == expr_kind::UNARY;
    if (numeric || (expression && is_vector_value(arg))) {
        ir::expr *value = sized(arg, lower_expr(arg));
        if (!numeric.value_or(is_signed_value(arg)) || value->kind == ir::expr_kind::SIGNED_CAST) {
            return value;
        }
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::SIGNED_CAST;
        node->a = value;
        return node;
    }
    report(e.line, e.column, "'to_integer' needs an 'unsigned' or 'signed' value");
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
    node->kind = ir::expr_kind::STRING_CONST;
    node->text = arena_string(unescaped);
    return node;
}

// A single-quoted literal's character, read as its plain ASCII code
// instead of the usual std_ulogic nine-value mapping (see
// lower_expr_as).
ir::expr *lowerer::lower_char_literal(const expr &e)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INT_CONST;
    char c = e.text.size() == 3 ? e.text[1] : '\0';
    node->text = arena_string(std::to_string(static_cast<int>(static_cast<unsigned char>(c))));
    return node;
}

// A whole array takes an aggregate or another array of its length, never a single element.
void lowerer::require_array_value(const expr &value, const ir::type &target)
{
    if (target.array_depth <= 0 || value.kind == expr_kind::OTHERS_FILL ||
        value.kind == expr_kind::ARRAY_AGGREGATE || value.kind == expr_kind::RECORD_AGGREGATE) {
        return;
    }
    if (value.kind == expr_kind::COND) {
        require_array_value(*value.b, target);
        require_array_value(*value.c, target);
        return;
    }
    std::optional<ir::type> source = prefix_type(value);
    if (!source || source->array_depth != target.array_depth) {
        report(value.line, value.column,
               std::format("a whole array of {} elements is assigned here, but the value isn't "
                           "one (assign an element with 'name(i)')",
                           target.array_depth));
    }
}

ir::expr *lowerer::int_literal(long long value)
{
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::INT_CONST;
    node->text = arena_string(std::to_string(value));
    return node;
}

// An aggregate as SV's assignment pattern. `expected` is the array (or vector) it fills.
ir::expr *lowerer::lower_pattern(const expr &e, const ir::type &expected)
{
    ir::type element{};
    if (expected.array_depth > 0) {
        element = expected;
        element.array_depth = 0;
        element.array_left_expr = nullptr;
        element.array_right_expr = nullptr;
    }
    std::vector<ir::expr *> values;
    std::vector<ir::expr *> keys;
    if (e.kind == expr_kind::OTHERS_FILL) {
        keys.push_back(nullptr);
        values.push_back(lower_expr_as(*e.a, element));
    } else if (e.kind == expr_kind::RECORD_AGGREGATE) {
        // Every choice is a plain name: an enumeration literal or constant used as an index.
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            expr name;
            name.text = e.field_names[i];
            name.line = e.line;
            name.column = e.column;
            keys.push_back(lower_expr(name));
            values.push_back(lower_expr_as(*e.args[i], element));
        }
    } else {
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            values.push_back(lower_expr_as(*e.args[i], element));
            if (e.choices.empty()) {
                continue;
            }
            const expr *choice = e.choices[i];
            if (!choice) {
                // Positional ahead of 'others': SV can't mix them, so give it its index.
                if (expected.array_depth <= 0 || expected.array_left_expr) {
                    report(e.line, e.column,
                           "positional and named elements can't be mixed in this aggregate yet");
                }
                auto offset = static_cast<long long>(i);
                bool descending = expected.array_descending;
                keys.push_back(int_literal(expected.array_left + (descending ? -offset : offset)));
            } else if (choice->kind == expr_kind::OTHERS_CHOICE) {
                keys.push_back(nullptr);
            } else {
                keys.push_back(lower_expr(*choice));
            }
        }
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::PATTERN;
    node->text = expected.record_type_name;
    node->args = hb::common::make_array<ir::expr *>(arena_, values);
    node->keys = hb::common::make_array<ir::expr *>(arena_, keys);
    return node;
}

// Lowers `e` with `expected`'s type as context: it decides how a quoted literal or an
// aggregate reads. Anything else goes to lower_expr unchanged.
ir::expr *lowerer::lower_expr_as(const expr &e, const ir::type &expected)
{
    bool aggregate = e.kind == expr_kind::OTHERS_FILL || e.kind == expr_kind::ARRAY_AGGREGATE ||
                     e.kind == expr_kind::RECORD_AGGREGATE;
    if ((aggregate && expected.array_depth > 0) ||
        (e.kind == expr_kind::ARRAY_AGGREGATE && expected.record_type_name.empty())) {
        return lower_pattern(e, expected);
    }
    if (e.kind == expr_kind::RECORD_AGGREGATE && !expected.record_type_name.empty()) {
        return lower_record_aggregate(e, expected.record_type_name);
    }
    if (e.kind == expr_kind::COND) {
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::COND;
        node->a = lower_expr(*e.a);
        node->b = lower_expr_as(*e.b, expected);
        node->c = lower_expr_as(*e.c, expected);
        return node;
    }
    if (expected.is_string && e.kind == expr_kind::VECTOR_LITERAL) {
        return lower_string_literal(e);
    }
    if (expected.width == 32 && expected.is_signed && !expected.is_vector &&
        expected.array_depth == 0) {
        return integer_operand(e, lower_expr(e)); // VHDL 'integer'
    }
    if (expected.is_char && e.kind == expr_kind::BIT_LITERAL) {
        return lower_char_literal(e);
    }
    // '(others => d)' with a non-constant 'd' has no fixed-width form the ordinary 'fill'
    // node's SV unsized-literal emission can use (constant-only). `expected`'s own width,
    // known here unlike in plain lower_expr, is enough to emit sized replication instead.
    if (e.kind == expr_kind::OTHERS_FILL && expected.width > 0 && !expected.is_string &&
        !expected.is_char && expected.enum_type_name.empty() && expected.record_type_name.empty() &&
        expected.array_depth == 0) {
        ir::expr *fill_value = lower_expr(*e.a);
        auto *node = arena_.make<ir::expr>();
        if (fill_value->kind != ir::expr_kind::BIT_CONST && !expected.width_expr.empty()) {
            return lower_pattern(e, expected);
        }
        if (fill_value->kind == ir::expr_kind::BIT_CONST) {
            node->kind = ir::expr_kind::FILL; // unchanged: SV's unsized '0/'1 already adapts
            node->a = fill_value;
        } else {
            node->kind = ir::expr_kind::REPLICATE;
            node->replicate_count = expected.width;
            node->a = fill_value;
        }
        return node;
    }
    return lower_expr(e);
}

// A VHDL 'string' indexes from 1; SV's own 'string' indexes from 0 --
// adjusted here once for both the read and write call sites.
ir::expr *lowerer::to_zero_based(ir::expr *one_based_index)
{
    auto *one = arena_.make<ir::expr>();
    one->kind = ir::expr_kind::INT_CONST;
    one->text = "1";
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::BINARY;
    node->bop = ir::binary_op::SUB;
    node->a = one_based_index;
    node->b = one;
    return node;
}

// Validates an assignment target, plain ('target') or indexed ('target(index)'), returning the
// lowered index, or nullptr for a plain target or after a reported error (undeclared name,
// index/no index on a wrong kind). A real error poisons ok_, which run() checks first.
lowerer::target_selector lowerer::lower_target_selector(std::string_view target, const expr *index,
                                                        std::string_view field, const expr *whole,
                                                        int line, int column)
{
    const ir::type *t = lookup(target);
    if (!t) {
        report(line, column, std::format("undeclared signal or port '{}'", target));
        return {};
    }
    if (std::string lname = to_lower(target);
        local_constants_.contains(lname) ||
        (!symbols_.contains(lname) && package_symbols_.contains(lname))) {
        report(line, column, std::format("'{}' is a constant and can't be assigned", target));
        return {};
    }
    if (whole) {
        ir::expr *lowered = lower_expr(*whole);
        if (lowered->kind == ir::expr_kind::SIGNED_CAST) {
            lowered = lowered->a; // a cast is not assignable, and the select needs none
        }
        write_to_original(lowered, target);
        return target_selector{nullptr, {}, lowered};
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
        return target_selector{nullptr, field_spelling(t->record_type_name, field)};
    }
    if (index && t->array_depth <= 0) {
        // Same single-bit selection as the read side on a plain vector: 'vec(i) <= ..;'.
        // Never on a scalar, enum or record (those use '.field'). A 'string' target is always
        // indexable regardless of `width`, as on the read side.
        if (!t->enum_type_name.empty() || !t->record_type_name.empty() ||
            (t->width <= 1 && !t->is_vector && !t->is_string)) {
            report(line, column, std::format("'{}' can't be indexed", target));
            return {};
        }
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

// The type an assignment's value must have; nullopt when the target is in error.
std::optional<ir::type> lowerer::assignment_type(std::string_view target, const expr *index,
                                                 std::string_view field, const expr *whole)
{
    if (whole) {
        return prefix_type(*whole);
    }
    expr base;
    base.kind = expr_kind::NAME;
    base.text = target;
    if (!field.empty()) {
        expr part;
        part.kind = expr_kind::FIELD;
        part.a = &base;
        part.text = field;
        return prefix_type(part);
    }
    const ir::type *t = lookup(target);
    if (!t) {
        return std::nullopt;
    }
    if (!index) {
        return *t;
    }
    ir::type element = *t;
    if (element.array_depth > 0) {
        element.array_depth = 0;
        element.array_left_expr = nullptr;
        element.array_right_expr = nullptr;
    } else {
        element = {};
    }
    return element;
}

// Whether an 'others'-less case over an enumeration leaves some value of its bits with no arm.
bool lowerer::has_spare_codes(const expr &selector, std::span<const ir::case_choice> cases)
{
    std::optional<ir::type> t = prefix_type(selector);
    if (!t || t->enum_type_name.empty() ||
        std::any_of(cases.begin(), cases.end(),
                    [](const ir::case_choice &c) { return c.is_others; })) {
        return false;
    }
    auto info = enum_types_.find(to_lower(t->enum_type_name));
    return info != enum_types_.end() && info->second.literal_spellings.size() < (1ULL << t->width);
}

ir::stmt *lowerer::lower_stmt(const stmt &s)
{
    auto *node = arena_.make<ir::stmt>();
    node->line = s.line;
    switch (s.kind) {
    case stmt_kind::ASSIGN: {
        node->kind = ir::stmt_kind::ASSIGN;
        node->is_variable = s.is_variable;
        node->target = s.target;
        target_selector sel =
            lower_target_selector(s.target, s.index, s.field, s.target_expr, s.line, s.column);
        node->index = sel.index;
        node->field = sel.field;
        node->target_expr = sel.whole;
        // A whole-variable target's type picks the right literal reading
        // (see lower_expr_as); an indexed/field target is a single
        // element, not the whole aggregate `lookup` resolves to.
        std::optional<ir::type> target_type =
            assignment_type(s.target, s.index, s.field, s.target_expr);
        if (target_type) {
            require_array_value(*s.value, *target_type);
        }
        node->value = target_type ? lower_expr_as(*s.value, *target_type) : lower_expr(*s.value);
        return node;
    }
    case stmt_kind::IF_STMT: {
        node->kind = ir::stmt_kind::IF_STMT;
        std::vector<ir::if_branch> branches;
        for (const if_branch &b : s.branches) {
            ir::if_branch ib;
            ib.condition = b.condition ? lower_expr(*b.condition) : nullptr;
            ib.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
            ib.line = b.line;
            branches.push_back(ib);
        }
        node->branches = hb::common::make_array<ir::if_branch>(arena_, branches);
        return node;
    }
    case stmt_kind::CASE_STMT: {
        node->kind = ir::stmt_kind::CASE_STMT;
        node->selector = sized(*s.selector, lower_expr(*s.selector));
        std::vector<ir::case_choice> choices;
        for (const case_choice &c : s.cases) {
            ir::case_choice ic;
            ic.line = c.line;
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
        node->has_spare_codes = has_spare_codes(*s.selector, node->cases);
        return node;
    }
    case stmt_kind::WAIT_UNTIL:
        report(s.line, s.column,
               "'wait' is only supported as the single leading statement of a process with no "
               "sensitivity list ('wait until <clock edge>')");
        node->kind = ir::stmt_kind::ASSIGN;
        node->value = placeholder();
        return node;
    case stmt_kind::ASSERT_STMT:
        node->kind = ir::stmt_kind::ASSERT_STMT;
        node->value = lower_expr(*s.value);
        node->assert_message =
            s.assert_has_message ? s.assert_message : std::string_view("Assertion violation.");
        node->assert_severity = map_severity_level(s.assert_severity);
        if (s.assert_report) {
            lower_report(*s.assert_report, *node);
        }
        return node;
    case stmt_kind::RETURN_STMT:
        node->kind = ir::stmt_kind::RETURN_STMT;
        // s.value is null only after a bare 'return;' was already
        // reported; current_return_type_ picks the right literal reading.
        node->value = placeholder();
        if (s.value) {
            node->value = current_return_type_ ? lower_expr_as(*s.value, *current_return_type_)
                                               : lower_expr(*s.value);
        }
        return node;
    case stmt_kind::EXIT_LOOP:
    case stmt_kind::NEXT_LOOP: {
        auto *leave = arena_.make<ir::stmt>();
        leave->kind = s.kind == stmt_kind::EXIT_LOOP ? ir::stmt_kind::LOOP_BREAK
                                                     : ir::stmt_kind::LOOP_CONTINUE;
        if (real_loops_ == 0) {
            report(s.line, s.column, "'exit'/'next' outside a 'for' loop");
        }
        if (!s.value) {
            return leave;
        }
        std::vector<ir::stmt *> body{leave};
        ir::if_branch when;
        when.condition = lower_expr(*s.value);
        when.body = hb::common::make_array<ir::stmt *>(arena_, body);
        std::vector<ir::if_branch> branches{when};
        node->kind = ir::stmt_kind::IF_STMT;
        node->branches = hb::common::make_array<ir::if_branch>(arena_, branches);
        return node;
    }
    case stmt_kind::FOR_LOOP:
        // Always expanded directly by lower_stmts below (unrolling
        // produces more than one ir::stmt per for_loop statement, which
        // a single-node return here can't); never actually reached.
        node->kind = ir::stmt_kind::ASSIGN;
        node->value = placeholder();
        return node;
    }
    return node; // unreachable
}

// Whether `e` uses `var` as a number rather than only to pick an element of `param`.
bool uses_index_value(const expr &e, const std::string &var, const std::string &param)
{
    auto is = [](std::string_view name, const std::string &lower) {
        return to_lower(name) == lower;
    };
    if (e.kind == expr_kind::NAME) {
        return is(e.text, var);
    }
    if (e.kind == expr_kind::CALL && is(e.callee, param) && e.args.size() == 1 &&
        e.args[0]->kind == expr_kind::NAME) {
        return false;
    }
    for (const expr *child : {e.a, e.b, e.c}) {
        if (child && uses_index_value(*child, var, param)) {
            return true;
        }
    }
    return std::any_of(e.args.begin(), e.args.end(),
                       [&](const expr *arg) { return uses_index_value(*arg, var, param); });
}

bool uses_index_value(std::span<stmt *> body, const std::string &var, const std::string &param)
{
    for (const stmt *s : body) {
        for (const expr *e : {s->index, s->target_expr, s->value, s->selector}) {
            if (e && uses_index_value(*e, var, param)) {
                return true;
            }
        }
        for (const if_branch &b : s->branches) {
            if ((b.condition && uses_index_value(*b.condition, var, param)) ||
                uses_index_value(b.body, var, param)) {
                return true;
            }
        }
        for (const case_choice &c : s->cases) {
            if (uses_index_value(c.body, var, param)) {
                return true;
            }
        }
        if (uses_index_value(s->body, var, param)) {
            return true;
        }
    }
    return false;
}

// Whether a 'range loop over `param`, anywhere in `body`, uses its index as a number.
bool counts_positions(std::span<stmt *> body, const std::string &param)
{
    for (const stmt *s : body) {
        if (s->kind == stmt_kind::FOR_LOOP && to_lower(s->loop_range_attribute_base) == param &&
            uses_index_value(s->body, to_lower(s->loop_var), param)) {
            return true;
        }
        for (const if_branch &b : s->branches) {
            if (counts_positions(b.body, param)) {
                return true;
            }
        }
        for (const case_choice &c : s->cases) {
            if (counts_positions(c.body, param)) {
                return true;
            }
        }
        if (counts_positions(s->body, param)) {
            return true;
        }
    }
    return false;
}

// Whether this loop body has an 'exit' or 'next' of its own (not one of a nested loop).
bool leaves_early(std::span<stmt *> body)
{
    for (const stmt *s : body) {
        if (s->kind == stmt_kind::EXIT_LOOP || s->kind == stmt_kind::NEXT_LOOP) {
            return true;
        }
        for (const if_branch &b : s->branches) {
            if (leaves_early(b.body)) {
                return true;
            }
        }
        for (const case_choice &c : s->cases) {
            if (leaves_early(c.body)) {
                return true;
            }
        }
    }
    return false;
}

// Lowers a loop over generic bounds with no usable value as a real SV 'for', if this is one.
bool lowerer::keep_symbolic_loop(const stmt &s, std::vector<ir::stmt *> &out)
{
    std::array<const expr *, 2> bounds{s.loop_first_bound_expr, s.loop_second_bound_expr};
    std::array<expr, 2> names;
    for (std::size_t i = 0; i < 2; ++i) {
        std::string_view name = i == 0 ? s.loop_first_bound_name : s.loop_second_bound_name;
        int offset = i == 0 ? s.loop_first_bound : s.loop_second_bound;
        if (!bounds.at(i) && !name.empty() && offset == 0) {
            names.at(i).text = name;
            bounds.at(i) = &names.at(i);
        }
    }
    std::array<std::string_view, 2> named{s.loop_first_bound_name, s.loop_second_bound_name};
    std::array<int, 2> offsets{s.loop_first_bound, s.loop_second_bound};
    std::array<expr, 2> literals;
    std::array<expr, 2> sums;
    std::array<std::string, 2> texts;
    for (std::size_t i = 0; i < 2; ++i) {
        if (bounds.at(i) || !s.loop_range_attribute_base.empty()) {
            continue;
        }
        literals.at(i).kind = expr_kind::INT_LITERAL;
        texts.at(i) = std::to_string(std::abs(offsets.at(i)));
        literals.at(i).text = arena_string(texts.at(i));
        if (named.at(i).empty()) {
            bounds.at(i) = &literals.at(i);
            continue;
        }
        names.at(i).text = named.at(i);
        sums.at(i).kind = expr_kind::BINARY;
        sums.at(i).bop = offsets.at(i) < 0 ? binary_op::SUB : binary_op::ADD;
        sums.at(i).a = &names.at(i);
        sums.at(i).b = &literals.at(i);
        bounds.at(i) = &sums.at(i);
    }
    if (!bounds.at(0) || !bounds.at(1) ||
        (!depends_on_generic(*bounds.at(0)) && !depends_on_generic(*bounds.at(1)))) {
        return false;
    }
    std::optional<long long> first =
        fold_const_expr(*bounds.at(0), constant_scope(), eval_context());
    std::optional<long long> last =
        fold_const_expr(*bounds.at(1), constant_scope(), eval_context());
    if (first && last && (s.loop_ascending ? *first <= *last : *first >= *last)) {
        return false; // unrolled, with a check that the generics give these bounds
    }
    ir::stmt *node = kept_loop(s, s.loop_ascending);
    node->loop_first_expr = lower_expr(*bounds[0]);
    node->loop_last_expr = lower_expr(*bounds[1]);
    out.push_back(node);
    return true;
}

// A 'for' statement that stays a loop: the variable is a run-time integer inside its body.
ir::stmt *lowerer::kept_loop(const stmt &s, bool ascending)
{
    std::string lvar = to_lower(s.loop_var);
    auto shadowed = symbols_.extract(lvar);
    std::optional<long long> unrolled;
    if (auto it = loop_vars_.find(lvar); it != loop_vars_.end()) {
        unrolled = it->second;
        loop_vars_.erase(it);
    }
    declare(s.loop_var, ir::type{32, true, {}, 0, {}, {}});
    bool added = symbolic_loops_.insert(lvar).second;
    auto *node = arena_.make<ir::stmt>();
    node->kind = ir::stmt_kind::FOR_LOOP;
    node->loop_var = s.loop_var;
    node->loop_ascending = ascending;
    ++real_loops_;
    node->body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(s.body));
    --real_loops_;
    if (added) {
        symbolic_loops_.erase(lvar);
    }
    symbols_.erase(lvar);
    if (shadowed) {
        symbols_.insert(std::move(shadowed));
    }
    if (unrolled) {
        loop_vars_[lvar] = *unrolled;
    }
    return node;
}

// Unrolls a sequential for-loop into `out`, or keeps it a loop where it must be one.
void lowerer::lower_for_loop_stmt(const stmt &s, std::vector<ir::stmt *> &out)
{
    std::optional<int> first;
    std::optional<int> second;
    bool ascending = s.loop_ascending;
    if (symbolic_param_ && is_unconstrained_param_name(to_lower(s.loop_range_attribute_base))) {
        // The width is only known at elaboration: a real loop over '$bits'.
        std::vector<ir::expr *> object{name_node(spelling_[to_lower(s.loop_range_attribute_base)])};
        auto *bits = arena_.make<ir::expr>();
        bits->kind = ir::expr_kind::CALL;
        bits->text = "$bits";
        bits->args = hb::common::make_array<ir::expr *>(arena_, object);
        ir::stmt *node = kept_loop(s, false); // from the leftmost element, as 'range does
        node->loop_first_expr = binary_node(ir::binary_op::SUB, bits, int_literal(1));
        node->loop_last_expr = int_literal(0);
        out.push_back(node);
        return;
    }
    if (!s.loop_range_attribute_base.empty()) {
        // Of the parameter being specialized, '(width-1 downto 0)' like every vector: the loop
        // runs from its leftmost element, which matters once it can 'exit'.
        if (is_unconstrained_param_name(to_lower(s.loop_range_attribute_base)) &&
            unconstrained_width() > 0) {
            ascending = false;
            first = unconstrained_width() - 1;
            second = 0;
        } else {
            const ir::type *t = lookup(s.loop_range_attribute_base);
            std::optional<long long> left = t ? type_bound(*t, "left") : std::nullopt;
            std::optional<long long> right = t ? type_bound(*t, "right") : std::nullopt;
            if (!left || !right) {
                report(s.line, s.column,
                       std::format("'{}'range' needs '{}' to be a vector or array of fixed size",
                                   s.loop_range_attribute_base, s.loop_range_attribute_base));
                return;
            }
            ascending = *left <= *right;
            first = static_cast<int>(*left);
            second = static_cast<int>(*right);
        }
    } else {
        if (keep_symbolic_loop(s, out)) {
            return;
        }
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
    if (s.loop_first_bound_expr && depends_on_generic(*s.loop_first_bound_expr)) {
        require_bound(lower_expr(*s.loop_first_bound_expr), *first, s.line, s.column);
    }
    if (s.loop_second_bound_expr && depends_on_generic(*s.loop_second_bound_expr)) {
        require_bound(lower_expr(*s.loop_second_bound_expr), *second, s.line, s.column + 1);
    }
    std::string lvar = to_lower(s.loop_var);
    std::optional<long long> previous;
    auto previous_it = loop_vars_.find(lvar);
    if (previous_it != loop_vars_.end()) {
        previous = previous_it->second;
    }
    if (leaves_early(s.body)) {
        // Unrolling can't express leaving a loop, so this one stays a loop.
        ir::stmt *node = kept_loop(s, ascending);
        node->loop_first = *first;
        node->loop_last = *second;
        out.push_back(node);
    } else if (ascending) {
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

// The low end of an argument's own index range; 0 for anything VHDL would renumber.
long long lowerer::lowest_index(const expr &e)
{
    if (e.kind == expr_kind::SLICE_READ) {
        const expr &low = e.slice_ascending ? *e.b : *e.c;
        return fold_const_expr(low, constant_scope(), eval_context()).value_or(1);
    }
    if (e.kind == expr_kind::NAME || e.kind == expr_kind::FIELD) {
        std::optional<ir::type> t = prefix_type(e);
        return t ? t->low : 0;
    }
    return 0;
}

// The type of an operand whose width a generic decides.
// A product is as wide as its two vectors together, a number counting as the other one's width.
std::optional<ir::type> lowerer::symbolic_product(const expr &e)
{
    std::optional<ir::type> left = symbolic_type(*e.a);
    std::optional<ir::type> right = symbolic_type(*e.b);
    if (!left && !right) {
        return std::nullopt;
    }
    auto length = [this](const expr &side, const std::optional<ir::type> &t) -> ir::expr * {
        if (t) {
            return symbolic_bound(*t, "length");
        }
        std::optional<int> width = expression_width(side);
        return width ? int_literal(*width) : nullptr;
    };
    ir::expr *a = length(*e.a, left);
    ir::expr *b = length(*e.b, right);
    if (!is_vector_value(*e.a)) {
        a = b;
    } else if (!is_vector_value(*e.b)) {
        b = a;
    }
    if (!a || !b) {
        return std::nullopt;
    }
    ir::type product = left ? *left : *right;
    product.width_hi_expr =
        binary_node(ir::binary_op::SUB, binary_node(ir::binary_op::ADD, a, b), int_literal(1));
    product.width_lo_expr = int_literal(0);
    product.width_expr = "generic"; // only ever tested for emptiness, never emitted
    product.low = 0;
    return product;
}

std::optional<ir::type> lowerer::symbolic_type(const expr &e)
{
    if (e.kind == expr_kind::BINARY && e.bop == binary_op::MUL) {
        return symbolic_product(e);
    }
    if (e.kind == expr_kind::BINARY && e.bop != binary_op::CONCAT) {
        std::optional<ir::type> a = symbolic_type(*e.a);
        return a ? a : symbolic_type(*e.b);
    }
    if (e.kind == expr_kind::UNARY) {
        return symbolic_type(*e.a);
    }
    std::optional<ir::type> t = prefix_type(e);
    if (!t || t->width_expr.empty() || t->array_depth > 0) {
        return std::nullopt;
    }
    return t;
}

// A call whose argument is as wide as a generic says: one SV function per such width, whose
// 'range loops are real loops over '$bits'.
ir::expr *lowerer::lower_symbolic_call(const expr &e, const function_decl &f, std::size_t index,
                                       const ir::type &arg)
{
    ir::type param = arg;
    param.low = 0;
    if (arg.width_hi_expr) {
        param.width_hi_expr = binary_node(ir::binary_op::SUB, ir::shared(arg.width_hi_expr),
                                          ir::shared(arg.width_lo_expr));
        param.width_lo_expr = int_literal(0);
    } else if (arg.low != 0) {
        report(e.line, e.column, "this argument's generic width isn't supported here yet");
        return placeholder();
    }
    std::string mangled = std::format("{}_g{}", f.name, functions_out_.size());
    // An unconstrained result must be the size of a variable with a fixed range.
    if (is_vector_family_type_name(to_lower(f.return_type.name)) &&
        !f.return_type.has_constant_range && !returned_width(f, {})) {
        report(e.line, e.column,
               std::format("'{}' returns a vector as wide as a generic says, which isn't "
                           "supported yet",
                           f.name));
        return placeholder();
    }
    std::optional<ir::type> outer = std::exchange(symbolic_param_, param);
    lower_function_specialization(f, {index}, 0, {}, mangled);
    symbolic_param_ = outer;
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::CALL;
    node->text = arena_string(mangled);
    std::vector<ir::expr *> args;
    for (expr *a : e.args) {
        args.push_back(lower_expr(*a));
    }
    node->args = hb::common::make_array<ir::expr *>(arena_, args);
    return node;
}

// The width of the variable a function returns, with its integer parameters as given.
std::optional<int> lowerer::returned_width(const function_decl &f, const constant_table &scalars)
{
    std::string_view name;
    auto find = [&](auto &&self, std::span<stmt *> body) -> void {
        for (const stmt *s : body) {
            if (s->kind == stmt_kind::RETURN_STMT && s->value &&
                s->value->kind == expr_kind::NAME) {
                name = s->value->text;
            }
            for (const if_branch &b : s->branches) {
                self(self, b.body);
            }
            for (const case_choice &c : s->cases) {
                self(self, c.body);
            }
            self(self, s->body);
        }
    };
    find(find, f.body);
    for (const variable_decl &v : f.locals) {
        if (to_lower(v.name) == to_lower(name) && v.type.has_constant_range &&
            v.type.first_bound_attribute_base.empty()) {
            constant_table previous = std::exchange(scalar_param_values_, scalars);
            std::optional<ir::type> t = lower_subtype(v.type);
            scalar_param_values_ = std::move(previous);
            return t ? std::optional<int>(t->width) : std::nullopt;
        }
    }
    return std::nullopt;
}

// The width of an unconstrained result, given the call's integer arguments, which also go
// into 'scalars' and into the specialization's name.
std::optional<int> lowerer::result_width(const expr &e, const function_decl &f,
                                         constant_table &scalars, std::string &suffix)
{
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        std::string pt = to_lower(f.params[i].type.name);
        if (pt != "natural" && pt != "integer" && pt != "positive") {
            continue;
        }
        std::optional<int> folded = fold_bound_expr(*e.args[i]);
        if (!folded) {
            return std::nullopt; // fold_bound_expr already reported why
        }
        if (depends_on_generic(*e.args[i])) {
            require_bound(lower_expr(*e.args[i]), *folded, e.line, e.column);
        }
        scalars[to_lower(f.params[i].name)] = *folded;
        suffix += std::format("_{}", *folded);
    }
    std::optional<int> size = returned_width(f, scalars);
    if (!size) {
        report(e.line, e.column,
               std::format("can't tell how wide '{}''s result is: return a variable with a "
                           "declared range",
                           f.name));
        return std::nullopt;
    }
    return size;
}

// A call to a function with no single SV signature: its width comes from this call, and one
// concrete function is built per distinct width.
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
        // The parameter is renumbered from 0, which only shows if a 'range index is a number.
        if (lowest_index(*e.args[idx]) != 0 &&
            counts_positions(f.body, to_lower(f.params[idx].name))) {
            report(e.args[idx]->line, e.args[idx]->column,
                   std::format("'{}' uses the positions of its argument, which starts above 0; "
                               "that isn't supported yet",
                               f.name));
            return placeholder();
        }
        std::optional<int> size = expression_width(*e.args[idx]);
        if (!size && param_indices.size() == 1) {
            if (std::optional<ir::type> t = symbolic_type(*e.args[idx])) {
                return lower_symbolic_call(e, f, idx, *t);
            }
        }
        if (!size) {
            report(e.args[idx]->line, e.args[idx]->column,
                   std::format("the width of this argument to '{}' must be known at conversion "
                               "time",
                               f.name));
            return placeholder();
        }
        if (i == 0) {
            width = *size;
        } else if (*size != width) {
            // All unconstrained parameters of one function are assumed to share one actual width
            // per call, as in every real case so far (e.g. 'sel_suv_f's 't'/'f'). VHDL has no other
            // sensible use for two differently sized ones in one call.
            report(e.line, e.column,
                   std::format("'{}''s own unconstrained parameters were called with "
                               "different widths ({} vs {}); not supported",
                               f.name, width, *size));
            return placeholder();
        }
    }
    // With no unconstrained parameter but an unconstrained return, the result's size is that of
    // the variable returned, given this call's integer arguments ('replicate_f', 'onehot_f').
    constant_table scalars;
    std::string suffix;
    if (param_indices.empty() && is_vector_family_type_name(to_lower(f.return_type.name)) &&
        !f.return_type.has_constant_range) {
        std::optional<int> size = result_width(e, f, scalars, suffix);
        if (!size) {
            return placeholder();
        }
        width = *size;
    }
    std::string mangled =
        suffix.empty() ? std::format("{}_{}", f.name, width) : std::string(f.name) + suffix;
    std::string lmangled = to_lower(mangled);
    if (!specialized_names_.contains(lmangled)) {
        if (specializing_names_.contains(lmangled)) {
            report(e.line, e.column,
                   std::format("'{}' cannot call itself (recursion isn't supported)", f.name));
            return placeholder();
        }
        specializing_names_.insert(lmangled);
        lower_function_specialization(f, param_indices, width, scalars, mangled);
        specializing_names_.erase(lmangled);
        specialized_names_.insert(lmangled);
    }
    std::vector<ir::expr *> args;
    args.reserve(e.args.size());
    const std::vector<std::size_t> &dropped = dropped_params_[lmangled];
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        if (std::find(dropped.begin(), dropped.end(), i) == dropped.end()) {
            args.push_back(integer_operand(*e.args[i], lower_expr(*e.args[i])));
        }
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::CALL;
    node->text = arena_string(mangled);
    node->args = hb::common::make_array<ir::expr *>(arena_, args);
    return node;
}

// Lowers one concrete-width specialization (see lower_unconstrained_call); the parameter's type
// comes from `width`. `scalar_param_idx`, when set (the 'replicate_f' shape), names the one
// integer-family parameter whose value *is* `width`, injected into `scalar_param_values_`.
void lowerer::lower_function_specialization(const function_decl &f,
                                            const std::vector<std::size_t> &param_indices,
                                            int width, const constant_table &scalars,
                                            const std::string &mangled_name)
{
    function_scope guard{*this, {}};

    std::optional<std::pair<std::vector<std::string>, int>> previous_width =
        unconstrained_param_width_;

    bool ok = true;
    std::vector<ir::param> params;
    for (std::size_t i = 0; i < f.params.size(); ++i) {
        const param_decl &p = f.params[i];
        bool is_unconstrained =
            std::find(param_indices.begin(), param_indices.end(), i) != param_indices.end();
        std::optional<ir::type> t;
        if (is_unconstrained && symbolic_param_) {
            t = symbolic_param_;
        } else if (is_unconstrained) {
            bool is_signed_type = to_lower(p.type.name) == "signed";
            t = ir::type{width, is_signed_type, {}, 0, {}, {}};
            t->is_vector = true;
            t->is_numeric = is_signed_type || to_lower(p.type.name) == "unsigned";
        } else {
            t = lower_subtype(p.type);
        }
        if (!t) {
            ok = false;
            continue;
        }
        if (!guard.add(p.name)) {
            report(p.type.line, p.type.column,
                   std::format("parameter '{}' is declared more than once", p.name));
            ok = false;
            continue;
        }
        declare(p.name, *t);
        std::string plname = to_lower(p.name);
        variable_names_.insert(plname);

        params.push_back(ir::param{p.name, *t});
    }

    std::vector<std::string> unconstrained_lnames;
    unconstrained_lnames.reserve(param_indices.size());
    for (std::size_t idx : param_indices) {
        unconstrained_lnames.push_back(to_lower(f.params[idx].name));
    }
    unconstrained_param_width_ = std::make_pair(unconstrained_lnames, width);

    constant_table previous_scalars = std::exchange(scalar_param_values_, scalars);

    std::optional<ir::type> return_type;
    if (is_vector_family_type_name(to_lower(f.return_type.name)) &&
        !f.return_type.has_constant_range) {
        bool is_signed_type = to_lower(f.return_type.name) == "signed";
        int size = symbolic_param_ ? returned_width(f, scalars).value_or(1) : width;
        return_type = ir::type{size, is_signed_type, {}, 0, {}, {}};
        return_type->is_vector = true;
        return_type->is_numeric = is_signed_type || to_lower(f.return_type.name) == "unsigned";
    } else {
        return_type = lower_subtype(f.return_type);
    }
    if (!return_type) {
        ok = false;
    }

    std::vector<ir::signal> locals;
    std::vector<ir::stmt *> initializers;
    for (const variable_decl &v : f.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!guard.add(v.name)) {
            report(v.type.line, v.type.column,
                   std::format("'{}' is declared more than once in this function", v.name));
            continue;
        }
        declare(v.name, *t);
        std::string vlname = to_lower(v.name);
        variable_names_.insert(vlname);

        locals.push_back(ir::signal{v.name, *t, {}});
        if (v.default_value) {
            initializers.push_back(lower_local_initializer(v, *t));
        }
    }

    std::optional<ir::type> previous_return_type = current_return_type_;
    current_return_type_ = return_type;
    std::vector<ir::stmt *> body = lower_stmts(f.body);
    body.insert(body.begin(), initializers.begin(), initializers.end());
    current_return_type_ = previous_return_type;
    unconstrained_param_width_ = previous_width;
    scalar_param_values_ = std::move(previous_scalars);
    if (!ok) {
        return;
    }

    ir::function fn;
    fn.name = arena_string(mangled_name);
    std::vector<std::size_t> &dropped = dropped_params_[to_lower(mangled_name)];
    for (std::size_t i = f.params.size(); i-- > 0;) { // backwards, as it erases
        std::string lname = to_lower(f.params[i].name);
        if (scalars.contains(lname) && !mentions(body, lname)) {
            params.erase(params.begin() + static_cast<std::ptrdiff_t>(i));
            dropped.push_back(i);
        }
    }
    fn.params = hb::common::make_array<ir::param>(arena_, params);
    fn.return_type = return_type.value_or(ir::type{}); // set: `ok` was checked
    fn.locals = hb::common::make_array<ir::signal>(arena_, locals);
    fn.body = hb::common::make_array<ir::stmt *>(arena_, body);
    functions_out_.push_back(fn);
}

// A target is lowered as a read is, and so may name a copy: the write goes to the signal, or the
// field of it, itself.
void lowerer::write_to_original(ir::expr *lowered, std::string_view target)
{
    ir::expr *root = lowered;
    while (root->a && (root->kind == ir::expr_kind::INDEX || root->kind == ir::expr_kind::FIELD ||
                       root->kind == ir::expr_kind::SLICE)) {
        root = root->a;
    }
    if (root->kind != ir::expr_kind::NAME) {
        return;
    }
    if (auto copy = field_copies_.find(root->text); copy != field_copies_.end()) {
        if (auto original = field_value(copy->second)) {
            *root = *original->first;
        }
    } else {
        root->text = target;
    }
}

// A fill of a slice a generic bounds may be empty, which SV's part-select can't be (not even in
// a branch that never runs). A loop over the bits means the same and may run no times.
ir::stmt *lowerer::fill_possibly_null_slice(const stmt &s)
{
    const expr *target = s.target_expr;
    if (s.kind != stmt_kind::ASSIGN || !target || target->kind != expr_kind::SLICE_READ ||
        !s.value || s.value->kind != expr_kind::OTHERS_FILL ||
        (!depends_on_generic(*target->b) && !depends_on_generic(*target->c))) {
        return nullptr;
    }
    const expr &high = target->slice_ascending ? *target->c : *target->b;
    const expr &low = target->slice_ascending ? *target->b : *target->c;
    auto *element = arena_.make<ir::expr>();
    element->kind = ir::expr_kind::INDEX;
    element->a = lower_expr(*target->a);
    write_to_original(element->a, s.target);
    element->b = name_node("hb_i");

    auto *assign = arena_.make<ir::stmt>();
    assign->kind = ir::stmt_kind::ASSIGN;
    assign->is_variable = s.is_variable;
    assign->target = s.target;
    assign->target_expr = element;
    assign->value = lower_expr(*s.value->a);

    std::vector<ir::stmt *> body{assign};
    auto *loop = arena_.make<ir::stmt>();
    loop->kind = ir::stmt_kind::FOR_LOOP;
    loop->loop_var = "hb_i";
    loop->loop_first_expr = lower_expr(low);
    loop->loop_last_expr = lower_expr(high);
    loop->body = hb::common::make_array<ir::stmt *>(arena_, body);
    return loop;
}

// Whether this assigns to a null slice, 'v(-1 downto 0)', which VHDL allows.
bool lowerer::assigns_nothing(const stmt &s)
{
    const expr *target = s.target_expr;
    if (s.kind != stmt_kind::ASSIGN || !target || target->kind != expr_kind::SLICE_READ ||
        depends_on_generic(*target->b) || depends_on_generic(*target->c)) {
        return false;
    }
    std::optional<long long> first = fold_const_expr(*target->b, constant_scope(), eval_context());
    std::optional<long long> second = fold_const_expr(*target->c, constant_scope(), eval_context());
    if (!first || !second) {
        return false;
    }
    return target->slice_ascending ? *second == *first - 1 : *first == *second - 1;
}

std::vector<ir::stmt *> lowerer::lower_stmts(std::span<stmt *> in)
{
    std::vector<ir::stmt *> out;
    out.reserve(in.size());
    for (stmt *s : in) {
        if (s->kind == stmt_kind::ASSERT_STMT && options_.drop_asserts) {
            continue; // '--opt assert=drop': omit it, not even as a no-op placeholder
        }
        if (s->kind == stmt_kind::FOR_LOOP) {
            lower_for_loop_stmt(*s, out);
            continue;
        }
        if (assigns_nothing(*s)) {
            continue;
        }
        if (ir::stmt *loop = fill_possibly_null_slice(*s)) {
            out.push_back(loop);
            continue;
        }
        out.push_back(lower_stmt(*s));
    }
    return out;
}

// Recognizes the clock-edge idioms supported here: rising_edge/falling_edge calls, and the
// equivalent "clk'event and clk = '1'" (or '0') form. nullopt means "not a clock edge" (ordinary
// combinational logic), not "malformed".
std::optional<std::pair<std::string_view, ir::clock_edge>>
lowerer::recognize_clock_edge(const expr &cond)
{
    if (cond.kind == expr_kind::CALL) {
        std::string lcallee = to_lower(cond.callee);
        bool rising = lcallee == "rising_edge";
        if ((rising || lcallee == "falling_edge") && cond.args.size() == 1 &&
            cond.args[0]->kind == expr_kind::NAME) {
            return std::make_pair(cond.args[0]->text,
                                  rising ? ir::clock_edge::POS : ir::clock_edge::NEG);
        }
        return std::nullopt;
    }
    if (cond.kind == expr_kind::BINARY && cond.bop == binary_op::LOGICAL_AND &&
        cond.a->kind == expr_kind::ATTRIBUTE && to_lower(cond.a->callee) == "event" &&
        cond.b->kind == expr_kind::BINARY && cond.b->bop == binary_op::EQ &&
        cond.b->a->kind == expr_kind::NAME && to_lower(cond.b->a->text) == to_lower(cond.a->text) &&
        cond.b->b->kind == expr_kind::BIT_LITERAL) {
        if (cond.b->b->text == "'1'") {
            return std::make_pair(cond.a->text, ir::clock_edge::POS);
        }
        if (cond.b->b->text == "'0'") {
            return std::make_pair(cond.a->text, ir::clock_edge::NEG);
        }
    }
    return std::nullopt;
}

std::optional<ir::async_control> lowerer::recognize_async_control(const expr &cond) const
{
    if (cond.kind != expr_kind::BINARY || cond.bop != binary_op::EQ ||
        cond.a->kind != expr_kind::NAME || cond.b->kind != expr_kind::BIT_LITERAL ||
        (cond.b->text != "'0'" && cond.b->text != "'1'")) {
        return std::nullopt;
    }
    const ir::type *t = find_symbol(to_lower(cond.a->text));
    if (!t || t->width != 1 || !t->width_expr.empty() || t->array_depth > 0 ||
        !t->enum_type_name.empty() || !t->record_type_name.empty()) {
        return std::nullopt;
    }
    return ir::async_control{cond.a->text,
                             cond.b->text == "'1'" ? ir::clock_edge::POS : ir::clock_edge::NEG};
}

void lowerer::collect_assigned_names(std::span<stmt *> body, std::unordered_set<std::string> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::ASSIGN:
            if (!s->is_variable) {
                out.insert(to_lower(s->target));
            }
            break;
        case stmt_kind::IF_STMT:
            for (const if_branch &b : s->branches) {
                collect_assigned_names(b.body, out);
            }
            break;
        case stmt_kind::CASE_STMT:
            for (const case_choice &c : s->cases) {
                collect_assigned_names(c.body, out);
            }
            break;
        case stmt_kind::FOR_LOOP:
            collect_assigned_names(s->body, out);
            break;
        case stmt_kind::WAIT_UNTIL:
        case stmt_kind::ASSERT_STMT:
        case stmt_kind::RETURN_STMT:
        case stmt_kind::EXIT_LOOP:
        case stmt_kind::NEXT_LOOP:
            break;
        }
    }
}

void lowerer::collect_signal_assign_sites(std::span<stmt *> body,
                                          std::vector<std::tuple<std::string_view, int, int>> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::ASSIGN:
            // A record field/array element target is excluded: two
            // writers of different fields/elements are independent
            // drivers, not one signal driven twice.
            if (!s->is_variable && s->field.empty() && !s->index && !s->target_expr) {
                out.emplace_back(s->target, s->line, s->column);
            }
            break;
        case stmt_kind::IF_STMT:
            for (const if_branch &b : s->branches) {
                collect_signal_assign_sites(b.body, out);
            }
            break;
        case stmt_kind::CASE_STMT:
            for (const case_choice &c : s->cases) {
                collect_signal_assign_sites(c.body, out);
            }
            break;
        case stmt_kind::FOR_LOOP:
            collect_signal_assign_sites(s->body, out);
            break;
        case stmt_kind::WAIT_UNTIL:
        case stmt_kind::ASSERT_STMT:
        case stmt_kind::RETURN_STMT:
        case stmt_kind::EXIT_LOOP:
        case stmt_kind::NEXT_LOOP:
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
    case expr_kind::NAME:
        out.insert(to_lower(e.text));
        break;
    case expr_kind::BIT_LITERAL:
    case expr_kind::INT_LITERAL:
    case expr_kind::VECTOR_LITERAL:
        break;
    case expr_kind::OTHERS_FILL:
    case expr_kind::UNARY:
        collect_read_names(*e.a, out);
        break;
    case expr_kind::BINARY:
        collect_read_names(*e.a, out);
        collect_read_names(*e.b, out);
        break;
    case expr_kind::CALL: {
        // 'mem(addr)' and 'vec(3)' are call-shaped: the object is read, not just the index.
        if (lookup(e.callee)) {
            out.insert(to_lower(e.callee));
        }
        for (expr *arg : e.args) {
            collect_read_names(*arg, out);
        }
        break;
    }
    case expr_kind::ATTRIBUTE:
        out.insert(to_lower(e.text));
        break;
    case expr_kind::COND:
        collect_read_names(*e.a, out);
        collect_read_names(*e.b, out);
        if (e.c) {
            collect_read_names(*e.c, out);
        }
        break;
    case expr_kind::FIELD:
        if (std::string path = field_path(e); !path.empty()) {
            out.insert(path); // one field of a signal, not all of it
        } else {
            collect_read_names(*e.a, out);
        }
        break;
    case expr_kind::ARRAY_AGGREGATE:
        for (const expr *v : e.args) {
            collect_read_names(*v, out);
        }
        break;
    case expr_kind::OTHERS_CHOICE:
        break;
    case expr_kind::RECORD_AGGREGATE:
        for (const expr *v : e.args) {
            collect_read_names(*v, out);
        }
        break;
    case expr_kind::SLICE_READ:
        // The prefix itself is read; the bound expressions ('b'/'c')
        // are always compile-time constants once lowered (see
        // lower_slice_read), never a real signal read.
        collect_read_names(*e.a, out);
        break;
    case expr_kind::INDEXED:
        collect_read_names(*e.a, out);
        collect_read_names(*e.args[0], out);
        break;
    }
}

void lowerer::collect_read_names(std::span<stmt *> body, std::unordered_set<std::string> &out)
{
    for (stmt *s : body) {
        switch (s->kind) {
        case stmt_kind::ASSIGN:
            if (s->index) {
                collect_read_names(*s->index, out);
            }
            // A deeper target's indices are read; its base name is not.
            for (const expr *part = s->target_expr; part; part = part->a) {
                for (const expr *index : part->args) {
                    collect_read_names(*index, out);
                }
            }
            collect_read_names(*s->value, out);
            break;
        case stmt_kind::IF_STMT:
            for (const if_branch &b : s->branches) {
                if (b.condition) {
                    collect_read_names(*b.condition, out);
                }
                collect_read_names(b.body, out);
            }
            break;
        case stmt_kind::CASE_STMT:
            collect_read_names(*s->selector, out);
            for (const case_choice &c : s->cases) {
                for (expr *v : c.values) {
                    collect_read_names(*v, out);
                }
                collect_read_names(c.body, out);
            }
            break;
        case stmt_kind::WAIT_UNTIL:
        case stmt_kind::ASSERT_STMT:
            collect_read_names(*s->value, out);
            break;
        case stmt_kind::RETURN_STMT:
        case stmt_kind::EXIT_LOOP:
        case stmt_kind::NEXT_LOOP:
            if (s->value) {
                collect_read_names(*s->value, out);
            }
            break;
        case stmt_kind::FOR_LOOP:
            // The loop variable itself is never a read of a signal/port
            // (it folds to a literal at lowering time, see loop_vars_),
            // so only the body's own reads matter here.
            collect_read_names(s->body, out);
            break;
        }
    }
}

namespace
{

// An expression's text, so that two writes to the same part compare equal.
std::string expr_key(const ir::expr &e)
{
    std::string key = std::format("{}:{}", static_cast<int>(e.kind), e.text);
    if (e.kind == ir::expr_kind::SLICE) {
        key += std::format("[{}:{}]", e.slice_hi, e.slice_lo);
    }
    for (const ir::expr *child : {e.a, e.b, e.slice_hi_expr, e.slice_lo_expr}) {
        if (child) {
            key += "(" + expr_key(*child) + ")";
        }
    }
    return key;
}

// A target's path: the signal, then each select inside the one before, separated by '|'.
std::string target_path(const ir::expr &e)
{
    switch (e.kind) {
    case ir::expr_kind::INDEX:
        return target_path(*e.a) + "|[" + expr_key(*e.b) + "]";
    case ir::expr_kind::FIELD:
        return target_path(*e.a) + "|." + std::string(e.text);
    case ir::expr_kind::SLICE:
        return target_path(*e.a) + "|" +
               (e.slice_hi_expr ? expr_key(*e.slice_hi_expr) + ":" + expr_key(*e.slice_lo_expr)
                                : std::format("{}:{}", e.slice_hi, e.slice_lo));
    default:
        return std::string(e.text);
    }
}

// The signals a list of statements writes: on every path ('always'), and at all ('ever').
struct written {
    std::set<std::string> always;
    std::set<std::string> ever;
};

// Whether writing `paths` writes all of `path`: itself, or something it is a part of.
bool covers(const std::set<std::string> &paths, const std::string &path)
{
    for (std::size_t end = path.find('|'); end != std::string::npos;
         end = path.find('|', end + 1)) {
        if (paths.contains(path.substr(0, end))) {
            return true;
        }
    }
    return paths.contains(path);
}

written writes_of(std::span<ir::stmt *> body);

// Of exhaustive alternatives, what every one of them writes is always written.
written writes_of_any(const std::vector<std::span<ir::stmt *>> &alternatives, bool exhaustive)
{
    std::vector<written> branches;
    written out;
    std::set<std::string> some;
    for (std::span<ir::stmt *> body : alternatives) {
        branches.push_back(writes_of(body));
        out.ever.insert(branches.back().ever.begin(), branches.back().ever.end());
        some.insert(branches.back().always.begin(), branches.back().always.end());
    }
    for (const std::string &path : some) {
        if (exhaustive && std::all_of(branches.begin(), branches.end(),
                                      [&](const written &w) { return covers(w.always, path); })) {
            out.always.insert(path);
        }
    }
    return out;
}

written writes_of(std::span<ir::stmt *> body)
{
    written out;
    for (const ir::stmt *s : body) {
        written inner;
        if (s->kind == ir::stmt_kind::ASSIGN && !s->is_variable) {
            std::string key(s->target);
            if (s->target_expr) {
                key = target_path(*s->target_expr);
            } else if (s->index) {
                key += "|[" + expr_key(*s->index) + "]";
            } else if (!s->field.empty()) {
                key += "|." + std::string(s->field);
            }
            key = to_lower(key); // VHDL ignores case
            inner = {{key}, {key}};
        } else if (s->kind == ir::stmt_kind::IF_STMT) {
            std::vector<std::span<ir::stmt *>> arms;
            for (const ir::if_branch &b : s->branches) {
                arms.push_back(b.body);
            }
            bool has_else = !s->branches.empty() && !s->branches.back().condition;
            inner = writes_of_any(arms, has_else);
        } else if (s->kind == ir::stmt_kind::CASE_STMT) {
            std::vector<std::span<ir::stmt *>> arms;
            for (const ir::case_choice &c : s->cases) {
                arms.push_back(c.body);
            }
            inner = writes_of_any(arms, true); // VHDL requires a case to cover every value
        } else if (s->kind == ir::stmt_kind::FOR_LOOP) {
            inner = writes_of(s->body);
        }
        out.always.insert(inner.always.begin(), inner.always.end());
        out.ever.insert(inner.ever.begin(), inner.ever.end());
    }
    return out;
}

// A signal that some path through `body` leaves (partly) unwritten, or empty.
std::string latched_signal(std::span<ir::stmt *> body)
{
    written w = writes_of(body);
    for (const std::string &path : w.ever) {
        if (!covers(w.always, path)) {
            return path.substr(0, path.find('|'));
        }
    }
    return {};
}

} // namespace

// Every name whose value an expression may take, for 'state-variable=error'. Unlike
// 'collect_read_names', an attribute such as 'v'length' doesn't count.
void mentioned(const expr *e, std::unordered_set<std::string> &out)
{
    if (!e || e->kind == expr_kind::ATTRIBUTE) {
        return; // 'length and its kin don't read the value
    }
    if (e->kind == expr_kind::NAME) {
        out.insert(hb::common::to_lower(e->text));
    }
    if (e->kind == expr_kind::CALL) {
        out.insert(hb::common::to_lower(e->callee));
    }
    mentioned(e->a, out);
    mentioned(e->b, out);
    mentioned(e->c, out);
    for (const expr *arg : e->args) {
        mentioned(arg, out);
    }
}

// What a statement itself reads, not counting the statements inside it.
void mentioned_by(const stmt &s, std::unordered_set<std::string> &out)
{
    mentioned(s.value, out);
    mentioned(s.index, out);
    mentioned(s.selector, out);
    mentioned(s.assert_report, out);
    for (const if_branch &b : s.branches) {
        mentioned(b.condition, out);
    }
    // A deeper target's indices and bounds are read; its base name is not.
    for (const expr *part = s.target_expr; part; part = part->a) {
        mentioned(part->b, out);
        mentioned(part->c, out);
        for (const expr *index : part->args) {
            mentioned(index, out);
        }
    }
}

std::optional<std::pair<ir::expr *, ir::type>> lowerer::field_value(const std::string &path)
{
    std::size_t dot = path.find('.');
    std::string lname = path.substr(0, dot);
    const ir::type *signal = lookup(lname);
    if (!signal || signal->array_depth > 0) {
        return std::nullopt;
    }
    auto record = record_types_.find(to_lower(signal->record_type_name));
    if (record == record_types_.end()) {
        return std::nullopt;
    }
    for (const auto &[field_lname, field_name, field_type] : record->second.fields) {
        if (field_lname != path.substr(dot + 1)) {
            continue;
        }
        auto *node = arena_.make<ir::expr>();
        node->kind = ir::expr_kind::FIELD;
        node->a = name_node(spelling_[lname]);
        node->text = field_name;
        return std::make_pair(node, field_type);
    }
    return std::nullopt;
}

// Empty, for a copy of the whole signal, when it is read whole, starts at a value, or a field read
// is an array, which can't be copied out of a record.
std::vector<std::string> lowerer::fields_to_copy(const std::string &lname,
                                                 const std::unordered_set<std::string> &reads)
{
    if (reads.contains(lname) || !initial_values_[lname].empty()) {
        return {};
    }
    std::vector<std::string> paths;
    for (const std::string &read : reads) {
        if (read.starts_with(lname + ".")) {
            paths.push_back(read);
        }
    }
    std::ranges::sort(paths); // the copies' order in the output
    bool has_array = std::ranges::any_of(paths, [&](const std::string &path) {
        auto field = field_value(path);
        return field && field->second.array_depth > 0;
    });
    if (has_array) {
        paths = {lname};
    }
    return paths;
}

void lowerer::add_read_copy(const std::string &path, int process_index, const ir::type &t,
                            ir::expr *value, std::span<ir::expr *> init,
                            std::vector<ir::stmt *> &snapshots)
{
    std::string shadow_str = std::format("{}__rw{}", path, process_index);
    std::ranges::replace(shadow_str, '.', '_');
    if (!declare_unique(shadow_str, 0, 0, "generated shadow signal")) {
        return; // a name this unlikely to collide isn't worth failing the build over
    }
    std::string_view shadow = arena_string(shadow_str);
    // The copy starts as its source does: an initial value alone would not rerun its block.
    region_->signals.push_back(ir::signal{shadow, t, init});
    raw_shadow_[path] = shadow;
    if (path.find('.') != std::string::npos) {
        field_copies_[shadow] = path;
    }

    auto *snap = arena_.make<ir::stmt>();
    snap->kind = ir::stmt_kind::ASSIGN;
    snap->is_variable = true; // blocking: the snapshot must take effect immediately
    snap->target = shadow;
    snap->value = value;
    snapshots.push_back(snap);
}

// Blocking assignment would show a read after a write the new value; VHDL gives the old (9.5.1).
// So reads use a copy (`read-after-write=temp`), made in a block of its own: made inside, a
// simulator wouldn't rerun the process when the signal changes.
void lowerer::lower_comb_process(const process_stmt &p, ir::process &out, int process_index)
{
    out.kind = ir::process_kind::COMB;

    std::unordered_set<std::string> writes;
    std::unordered_set<std::string> reads;
    collect_assigned_names(p.body, writes);
    collect_read_names(p.body, reads);

    std::vector<ir::stmt *> snapshots;
    raw_shadow_.clear();
    field_copies_.clear();
    // Sorted, so that the copies come out in one order on every platform.
    for (const std::string &lname : std::set<std::string>(writes.begin(), writes.end())) {
        std::vector<std::string> fields = fields_to_copy(lname, reads);
        if ((!reads.contains(lname) && fields.empty()) || variable_names_.contains(lname)) {
            continue;
        }
        const ir::type *t = lookup(lname);
        if (!t) {
            continue; // the assignment itself will report "undeclared"
        }
        if (options_.refuse.read_after_write) {
            report(p.line, p.column,
                   std::format("--opt read-after-write=error: this process reads and assigns '{}'",
                               spelling_[lname]));
            continue;
        }
        for (const std::string &path : fields) {
            if (auto field = field_value(path)) {
                add_read_copy(path, process_index, field->second, field->first, {}, snapshots);
            }
        }
        if (fields.empty()) {
            add_read_copy(lname, process_index, *t, name_node(spelling_[lname]),
                          initial_values_[lname], snapshots);
        }
    }

    std::vector<ir::stmt *> body = lower_stmts(p.body);
    raw_shadow_.clear();
    field_copies_.clear();

    if (!snapshots.empty()) {
        ir::process copy;
        copy.kind = ir::process_kind::COMB;
        copy.is_copy = true;
        copy.body = hb::common::make_array<ir::stmt *>(arena_, snapshots);
        region_->processes.push_back(copy); // ahead of 'out', which the caller adds
    }
    out.body = hb::common::make_array<ir::stmt *>(arena_, body);

    // SV's 'always_comb' may not hold a value, and tools drop the condition that would.
    if (std::string held = latched_signal(body); !held.empty()) {
        out.kind = ir::process_kind::LATCH;
        diagnostics_.report(hb::common::severity::WARNING, {file_name_, p.line, p.column},
                            std::format("this process infers a latch: '{}' keeps its value on "
                                        "some path",
                                        spelling_[held]),
                            "LATCH");
    }
}

// A process whose one 'if' ends in a clock test. None when no branch tests an edge, so it is
// combinational; otherwise whether it could be lowered.
std::optional<bool> lowerer::lower_edge_process(const process_stmt &p, ir::process &out)
{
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
        bool listed =
            std::any_of(p.sensitivity.begin(), p.sensitivity.end(), [&](std::string_view name) {
                return name == "all" || to_lower(name) == to_lower(clk->first);
            });
        if (!listed) {
            report(b.condition->line, b.condition->column,
                   std::format("process is not sensitive to '{}', the signal its clock-edge "
                               "condition uses",
                               clk->first));
            return false;
        }
        // Branches ahead of the clock edge act without it, as synthesis reads them.
        std::vector<ir::async_control> resets;
        for (std::size_t j = 0; j < i; ++j) {
            std::optional<ir::async_control> reset =
                recognize_async_control(*top.branches[j].condition);
            if (!reset) {
                report(top.branches[j].condition->line, top.branches[j].condition->column,
                       "a condition ahead of the clock edge is an asynchronous reset, so it "
                       "must be '<signal> = '0'' or '<signal> = '1'' on a single bit");
                return false;
            }
            resets.push_back(*reset);
        }
        out.resets = hb::common::make_array<ir::async_control>(arena_, resets);
        out.kind = ir::process_kind::FF;
        // NOLINTBEGIN(bugprone-unchecked-optional-access): checked at the top of the loop
        out.clock = clk->first;
        out.edge = clk->second;
        // NOLINTEND(bugprone-unchecked-optional-access)
        if (i == 0) {
            out.clock_line = top.line;
            out.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
            return true;
        }
        std::vector<ir::if_branch> branches;
        for (std::size_t j = 0; j < i; ++j) {
            ir::if_branch ib;
            ib.line = top.branches[j].line;
            ib.condition = lower_expr(*top.branches[j].condition);
            ib.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(top.branches[j].body));
            branches.push_back(ib);
        }
        ir::if_branch else_branch; // the clock branch becomes the implicit 'else'
        else_branch.line = b.line;
        else_branch.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(b.body));
        branches.push_back(else_branch);

        auto *wrapper = arena_.make<ir::stmt>();
        wrapper->line = top.line;
        wrapper->kind = ir::stmt_kind::IF_STMT;
        wrapper->branches = hb::common::make_array<ir::if_branch>(arena_, branches);
        std::vector<ir::stmt *> body{wrapper};
        out.body = hb::common::make_array<ir::stmt *>(arena_, body);
        return true;
    }
    return std::nullopt;
}

void lowerer::note_variables(const concurrent_region &r, bool is_copied,
                             std::unordered_set<std::string> &seen)
{
    for (const process_stmt &p : r.processes) {
        for (const variable_decl &v : p.locals) {
            std::string lname = to_lower(v.name);
            if (!seen.insert(lname).second || is_copied) {
                repeated_variables_.insert(lname);
            }
        }
    }
    for (const block_decl &block : r.blocks) {
        note_variables(block, is_copied, seen);
    }
    for (const for_generate_decl &g : r.for_generates) {
        note_variables(g.body, true, seen);
    }
    for (const if_generate_decl &g : r.if_generates) {
        for (const if_generate_branch &branch : g.branches) {
            note_variables(branch.body, is_copied, seen);
        }
    }
}

bool lowerer::lower_process(const process_stmt &p, ir::process &out, int process_index)
{
    // Unscopes process-local variables (and their symbol-table entries)
    // on every exit path, however this function returns.
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): an aggregate, built with braces
    struct variable_scope {
        lowerer *self;
        std::vector<std::string> names;
        std::vector<std::pair<std::string, ir::type>> hidden;
        std::vector<ir::signal> locals;
        ir::process &out;
        ~variable_scope()
        {
            for (const std::string &n : names) {
                self->symbols_.erase(n);
                self->variable_names_.erase(n);
            }
            for (const auto &[n, t] : hidden) {
                self->symbols_[n] = t;
            }
            out.locals = hb::common::make_array<ir::signal>(self->arena_, locals);
        }
    } scope{this, {}, {}, {}, out};

    for (const variable_decl &v : p.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (v.default_value) {
            report(v.type.line, v.type.column,
                   std::format("process variable '{}' has an initial value, which isn't "
                               "supported yet: it is set once, not on each run of the process",
                               v.name));
        }
        std::string lname = to_lower(v.name);
        // Variables are normally declared in the module. A name already taken there, or used by
        // another process too, is declared inside this process's block instead.
        bool local = declared_names_.contains(lname) || repeated_variables_.contains(lname);
        if (auto it = symbols_.find(lname); it != symbols_.end()) {
            scope.hidden.emplace_back(lname, it->second);
        }
        declared_names_.insert(lname);
        declare(v.name, *t);
        variable_names_.insert(lname);
        scope.names.push_back(lname);
        (local ? scope.locals : region_->signals)
            .push_back(ir::signal{v.name, *t, {}, v.type.line});
    }

    if (options_.refuse.state_variables) {
        refuse_held_variables(p, {scope.names.begin(), scope.names.end()});
    }

    if (!p.sensitivity.empty() && p.body.size() == 1 && p.body[0]->kind == stmt_kind::IF_STMT) {
        if (std::optional<bool> is_lowered = lower_edge_process(p, out)) {
            return *is_lowered;
        }
    }

    // The 'wait until <clock edge>' idiom: a process with no sensitivity list whose first (and only
    // recognized) statement is a wait. Everything after it is the clocked body, the same as the
    // sensitivity-list form, minus the clock check (the wait is it).
    if (p.sensitivity.empty() && !p.body.empty() && p.body[0]->kind == stmt_kind::WAIT_UNTIL) {
        if (options_.refuse.wait_process) {
            report(p.body[0]->line, p.body[0]->column,
                   "--opt wait-process=error: this process is clocked by 'wait until'");
            return false;
        }
        auto clk = recognize_clock_edge(*p.body[0]->value);
        if (!clk) {
            report(p.body[0]->line, p.body[0]->column,
                   "'wait until' needs a recognized clock-edge condition (rising_edge(..), "
                   "falling_edge(..) or 'event)");
            return false;
        }
        out.kind = ir::process_kind::FF;
        out.clock = clk->first;
        out.edge = clk->second;
        out.body = hb::common::make_array<ir::stmt *>(arena_, lower_stmts(p.body.subspan(1)));
        return true;
    }

    lower_comb_process(p, out, process_index);
    return true;
}

// Lowers one instance's generic or port map against the entity's declared names (`decl_names`).
// Positional items take the next name. Reports and continues past unknown or duplicate formals,
// and a surplus positional item. False on error.
const lowerer::record_info *lowerer::port_record(std::span<const port_decl *const> ports,
                                                 std::string_view name) const
{
    for (const port_decl *port : ports) {
        if (to_lower(port->name) == to_lower(name)) {
            auto record = record_types_.find(to_lower(port->type.name));
            return record == record_types_.end() ? nullptr : &record->second;
        }
    }
    return nullptr;
}

bool lowerer::same_field_order(const record_info &a, const record_info &b)
{
    return std::ranges::equal(a.fields, b.fields, [](const auto &x, const auto &y) {
        return std::get<0>(x) == std::get<0>(y);
    });
}

bool lowerer::same_field_types(const record_info &a, const record_info &b)
{
    return std::ranges::all_of(a.fields, [&](const auto &x) {
        const ir::type &want = std::get<2>(x);
        return std::ranges::any_of(b.fields, [&](const auto &y) {
            const ir::type &have = std::get<2>(y);
            return std::get<0>(x) == std::get<0>(y) && want.width == have.width &&
                   want.width_expr == have.width_expr && want.is_signed == have.is_signed &&
                   want.array_depth == have.array_depth &&
                   want.enum_type_name == have.enum_type_name &&
                   want.record_type_name == have.record_type_name;
        });
    });
}

bool lowerer::lower_association_list(std::span<association_item> items,
                                     const std::vector<std::string_view> &decl_names,
                                     bool is_generic, std::string_view entity_name,
                                     std::vector<ir::connection> &out,
                                     std::span<const port_decl *const> ports)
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
        ir::expr *actual = nullptr;
        if (!item.is_open) {
            // A literal that isn't bits can only be meant for a 'string' generic.
            bool text = is_generic && item.actual->kind == expr_kind::VECTOR_LITERAL &&
                        item.actual->text.find_first_not_of("\"01UXZWLH-") != std::string::npos;
            const record_info *record = port_record(ports, decl_name);
            if (text) {
                actual = lower_string_literal(*item.actual);
            } else if (record && item.actual->kind == expr_kind::RECORD_AGGREGATE) {
                actual = lower_record_aggregate(*item.actual, record->name);
            } else {
                actual = lower_expr(*item.actual);
            }
        }
        out.push_back(ir::connection{decl_name, actual});
    }
    return ok;
}

// A component's declared name goes in an unordered_map for lookup (e.g. default-binding
// resolution). Entities are built once up front (build_entity_registry), but a component_decl is
// architecture-local, so lower_component_decl adds one entry at a time.
void lowerer::lower_component_decl(const component_decl &c)
{
    std::string lname = to_lower(c.name);
    if (components_.contains(lname)) {
        report(c.line, c.column, std::format("component '{}' is declared more than once", c.name));
        return;
    }
    entity_signature sig;
    sig.name = c.name;
    for (const generic_decl &g : c.generics) {
        sig.generic_names.push_back(g.name);
    }
    for (const port_decl &p : c.ports) {
        sig.port_names.push_back(p.name);
        sig.ports.push_back(&p);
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

    // An unconstrained vector parameter, or an unconstrained vector return type with no such
    // parameter (NEORV32's 'replicate_f', sized by a plain parameter's value instead), has no
    // single SV signature -- deferred, called lazily per call site (lower_unconstrained_call).
    bool has_unconstrained_param = false;
    for (const param_decl &p : f.params) {
        if (is_vector_family_type_name(to_lower(p.type.name)) && !p.type.has_constant_range) {
            has_unconstrained_param = true;
            break;
        }
    }
    bool has_unconstrained_return = is_vector_family_type_name(to_lower(f.return_type.name)) &&
                                    !f.return_type.has_constant_range;
    if (has_unconstrained_param || has_unconstrained_return) {
        unconstrained_functions_[lname] = &f;
        return std::nullopt;
    }

    // A function's params and locals never reach module scope. The RAII guard unscopes them all,
    // and also erases them from declared_names_, so a param may reuse a later port's name.
    // (declared_names_ keeps module-scope names unique.)
    function_scope guard{*this, {}};

    bool ok = true;
    std::vector<ir::param> params;
    for (const param_decl &p : f.params) {
        std::optional<ir::type> t = lower_subtype(p.type);
        if (!t) {
            ok = false;
            continue;
        }
        if (!guard.add(p.name)) {
            report(p.type.line, p.type.column,
                   std::format("parameter '{}' is declared more than once", p.name));
            ok = false;
            continue;
        }
        declare(p.name, *t);
        std::string plname = to_lower(p.name);
        variable_names_.insert(plname);

        params.push_back(ir::param{p.name, *t});
    }

    std::optional<ir::type> return_type = lower_subtype(f.return_type);
    if (!return_type) {
        ok = false;
    }

    std::vector<ir::signal> locals;
    std::vector<ir::stmt *> initializers;
    for (const variable_decl &v : f.locals) {
        std::optional<ir::type> t = lower_subtype(v.type);
        if (!t) {
            continue;
        }
        if (!guard.add(v.name)) {
            report(v.type.line, v.type.column,
                   std::format("'{}' is declared more than once in this function", v.name));
            continue;
        }
        declare(v.name, *t);
        std::string vlname = to_lower(v.name);
        variable_names_.insert(vlname);

        locals.push_back(ir::signal{v.name, *t, {}});
        if (v.default_value) {
            initializers.push_back(lower_local_initializer(v, *t));
        }
    }

    std::optional<ir::type> previous_return_type = current_return_type_;
    current_return_type_ = return_type;
    std::vector<ir::stmt *> body = lower_stmts(f.body);
    body.insert(body.begin(), initializers.begin(), initializers.end());
    current_return_type_ = previous_return_type;
    if (!ok) {
        return std::nullopt;
    }

    ir::function fn;
    fn.name = f.name;
    fn.params = hb::common::make_array<ir::param>(arena_, params);
    fn.return_type = return_type.value_or(ir::type{}); // set: `ok` was checked
    fn.locals = hb::common::make_array<ir::signal>(arena_, locals);
    fn.body = hb::common::make_array<ir::stmt *>(arena_, body);

    // Registered only after its body lowers: a function calling itself (directly, or via a later
    // one calling back) is not supported (no synthesis mapping), so such a call is not found and
    // gets the usual "unknown function" error.
    std::vector<ir::type> param_types;
    param_types.reserve(params.size());
    for (const ir::param &p : params) {
        param_types.push_back(p.kind);
    }
    functions_[lname] = function_info{f.name, f.params.size(), std::move(param_types),
                                      return_type.value_or(ir::type{})};
    return fn;
}

// Only a default that means the same in every scope can be written at the instance.
ir::expr *lowerer::constant_default(const expr &e)
{
    std::string name = e.kind == expr_kind::NAME ? to_lower(e.text) : std::string{};
    bool constant = e.kind == expr_kind::BIT_LITERAL || e.kind == expr_kind::VECTOR_LITERAL ||
                    e.kind == expr_kind::INT_LITERAL || name == "true" || name == "false" ||
                    (e.kind == expr_kind::OTHERS_FILL && e.a->kind == expr_kind::BIT_LITERAL);
    return constant ? lower_expr(e) : nullptr;
}

// A port's '(others => ..)' default: Verilog has no unsized fill, so a literal-bounded port tells
// the fill its width. Any other port leaves it to the emitter.
void lowerer::give_fill_width(ir::expr *actual, const subtype_indication &type)
{
    bool literal = type.has_constant_range && type.first_expr && type.second_expr &&
                   type.first_expr->kind == expr_kind::INT_LITERAL &&
                   type.second_expr->kind == expr_kind::INT_LITERAL &&
                   type.first_bound_name.empty() && type.second_bound_name.empty();
    if (actual && actual->kind == ir::expr_kind::FILL && literal) {
        actual->width = std::abs(type.first_bound - type.second_bound) + 1;
    }
}

// VHDL gives an unassociated or 'open' input its default and lets an output stay unconnected.
// A component's default wins over the entity's, which covers the ports a component leaves out.
bool lowerer::connect_omitted_ports(const instance_decl &inst, const entity_signature &declared,
                                    const entity_signature &entity,
                                    std::vector<ir::connection> &ports)
{
    bool ok = true;
    for (const port_decl *port : entity.ports) {
        std::string lname = to_lower(port->name);
        auto conn = std::find_if(ports.begin(), ports.end(), [&](const ir::connection &c) {
            return to_lower(c.name) == lname;
        });
        bool listed = conn != ports.end();
        if (listed && conn->actual) {
            continue;
        }
        const expr *value = port->default_value;
        for (const port_decl *local : declared.ports) {
            if (local->default_value && to_lower(local->name) == lname) {
                value = local->default_value;
            }
        }
        ir::expr *actual = nullptr;
        if (port->mode == port_mode::IN_MODE && value) {
            actual = constant_default(*value);
            give_fill_width(actual, port->type);
            if (!actual) {
                report(inst.line, inst.column,
                       std::format("input port '{}' is left unconnected and its default isn't a "
                                   "literal: connect it explicitly",
                                   port->name));
                ok = false;
                continue;
            }
        } else if (port->mode == port_mode::IN_MODE && !listed) {
            report(inst.line, inst.column,
                   std::format("input port '{}' of entity '{}' is not connected and has no "
                               "default",
                               port->name, inst.entity_name));
            ok = false;
            continue;
        }
        if (listed) {
            conn->actual = actual;
        } else {
            ports.push_back(ir::connection{port->name, actual});
        }
    }
    return ok;
}

// What the instance's maps are checked against: the component's declaration or the entity's.
// None, having said why, when it names nothing that can be instantiated.
const entity_signature *lowerer::instance_signature(const instance_decl &inst)
{
    const entity_signature *sig = nullptr;
    if (inst.is_component) {
        auto comp_it = components_.find(to_lower(inst.entity_name));
        if (comp_it == components_.end()) {
            report(inst.line, inst.column,
                   std::format("component '{}' is not declared in this architecture",
                               inst.entity_name));
            return nullptr;
        }
        sig = &comp_it->second;
        // Default binding (docs/CHECKLIST.md M4; no 'configuration' support): the component's
        // instantiations still need a real entity of the exact same name to become an SV module
        // instantiation.
        if (!entities_.contains(to_lower(inst.entity_name))) {
            report(inst.line, inst.column,
                   std::format("no entity named '{}' found for component '{}''s default "
                               "binding (a 'configuration' choosing a different one isn't "
                               "supported yet)",
                               inst.entity_name, inst.entity_name));
            return nullptr;
        }
    } else {
        auto entity_it = entities_.find(to_lower(inst.entity_name));
        if (entity_it == entities_.end()) {
            report(inst.line, inst.column,
                   std::format("instantiated entity '{}' is not declared in any input file",
                               inst.entity_name));
            return nullptr;
        }
        sig = &entity_it->second;
        if (!inst.architecture_name.empty()) {
            // An explicit 'entity(arch)' must name a real architecture of this entity:
            // only the last-declared one is converted (entity_signature), so it must be that one,
            // or it would disagree with the SV module.
            if (sig->architecture_names.empty()) {
                report(inst.line, inst.column,
                       std::format("entity '{}' has no architecture declared, so '{}' can't "
                                   "be selected for it",
                                   inst.entity_name, inst.architecture_name));
                return nullptr;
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
                return nullptr;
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
                return nullptr;
            }
        }
    }
    return sig;
}

void lowerer::type_connections(const entity_signature &entity, std::vector<ir::connection> &ports)
{
    for (ir::connection &c : ports) {
        // Verilog output needs to know which connections the instance drives.
        for (const port_decl *declared : entity.ports) {
            if (to_lower(declared->name) == to_lower(c.name)) {
                c.dir = ir::port_dir::OUTPUT;
                if (declared->mode == port_mode::IN_MODE) {
                    c.dir = ir::port_dir::INPUT;
                } else if (declared->mode == port_mode::INOUT_MODE) {
                    c.dir = ir::port_dir::INOUT;
                }
                std::string lname = to_lower(declared->type.name);
                if (auto record = record_types_.find(lname); record != record_types_.end()) {
                    c.port_kind.record_type_name = record->second.name;
                } else if (auto array = array_types_.find(lname);
                           array != array_types_.end() && !array->second.unconstrained &&
                           !declared->type.has_constant_range) {
                    c.port_kind = array_of(array->second, array->second.left, array->second.right);
                }
            }
        }
    }
}

std::optional<ir::instance> lowerer::lower_instance(const instance_decl &inst)
{
    if (!declare_unique(inst.label, inst.line, inst.column, "instance")) {
        return std::nullopt;
    }
    const entity_signature *sig = instance_signature(inst);
    if (!sig) {
        return std::nullopt;
    }

    std::vector<ir::connection> generics;
    bool generics_ok = lower_association_list(inst.generic_map, sig->generic_names,
                                              /*is_generic=*/true, inst.entity_name, generics);
    std::vector<ir::connection> ports;
    bool ports_ok = lower_association_list(inst.port_map, sig->port_names, /*is_generic=*/false,
                                           inst.entity_name, ports, sig->ports);
    if (generics_ok) {
        observe_instance_generics(inst, generics);
    }
    const entity_signature &entity = entities_.at(to_lower(inst.entity_name));
    if (!generics_ok || !ports_ok || !connect_omitted_ports(inst, *sig, entity, ports)) {
        return std::nullopt;
    }

    auto respell = [](std::vector<ir::connection> &connections,
                      const std::vector<std::string_view> &names) {
        for (ir::connection &c : connections) {
            for (std::string_view name : names) {
                if (to_lower(name) == to_lower(c.name)) {
                    c.name = name;
                }
            }
        }
    };
    respell(generics, entity.generic_names);
    respell(ports, entity.port_names);

    type_connections(entity, ports);
    ir::instance result;
    result.label = inst.label;
    result.module_name = entity.name;
    result.generics = hb::common::make_array<ir::connection>(arena_, generics);
    result.ports = hb::common::make_array<ir::connection>(arena_, ports);
    return result;
}

// A built 'report' message becomes a format string and its arguments.
void lowerer::lower_report(const expr &e, ir::stmt &out)
{
    std::string format;
    std::vector<ir::expr *> args;
    auto walk = [&](auto &&self, const expr &part) -> void {
        if (part.kind == expr_kind::BINARY && part.bop == binary_op::CONCAT) {
            self(self, *part.a);
            self(self, *part.b);
        } else if (part.kind == expr_kind::VECTOR_LITERAL && part.text.size() >= 2) {
            std::string_view body = part.text.substr(1, part.text.size() - 2);
            for (std::size_t i = 0; i < body.size(); ++i) {
                format += body[i] == '%' ? "%%" : std::string(1, body[i]);
                i += body[i] == '"' ? std::size_t{1}
                                    : std::size_t{0}; // VHDL doubles a quote inside a string
            }
        } else if (part.kind == expr_kind::ATTRIBUTE && to_lower(part.callee) == "image" &&
                   part.b) {
            format += "%0d";
            args.push_back(lower_expr(*part.b));
        } else {
            format += "%s";
            args.push_back(lower_expr(part));
        }
    };
    walk(walk, e);
    out.assert_message = arena_string(format);
    out.assert_args = hb::common::make_array<ir::expr *>(arena_, args);
}

ir::process lowerer::lower_concurrent_assert(const concurrent_assert &a)
{
    auto *node = arena_.make<ir::stmt>();
    node->kind = ir::stmt_kind::ASSERT_STMT;
    node->line = a.line;
    node->value = lower_expr(*a.condition);
    node->assert_message =
        a.assert_has_message ? a.assert_message : std::string_view("Assertion violation.");
    node->assert_severity = map_severity_level(a.assert_severity);
    if (a.assert_report) {
        lower_report(*a.assert_report, *node);
    }

    ir::process proc;
    proc.kind = ir::process_kind::COMB;
    std::vector<ir::stmt *> body{node};
    proc.body = hb::common::make_array<ir::stmt *>(arena_, body);
    return proc;
}

void lowerer::check_nine_value(const expr &e, std::string_view values)
{
    std::size_t at = values.find_first_of("UW-LH");
    if (options_.refuse.nine_value && at != std::string_view::npos) {
        report(e.line, e.column,
               std::format("--opt nine-value=error: '{}' is not one of 0, 1, x and z", values[at]));
    }
}

bool lowerer::refuses_initial_value(const expr &value, std::string_view what, std::string_view name)
{
    if (!options_.refuse.initial_values) {
        return false;
    }
    report(value.line, value.column,
           std::format("--opt init-value=error: {} '{}' has an initial value", what, name));
    return true;
}

// Adds to `held` those of `variables` that `body` may read before it assigns them: they would
// hold a value from the run before. Assigning a part of one doesn't count.
void lowerer::find_held(std::span<stmt *> body, const std::unordered_set<std::string> &variables,
                        std::unordered_set<std::string> &assigned, std::set<std::string> &held)
{
    // What every one of several alternative paths assigns.
    std::optional<std::unordered_set<std::string>> common;
    auto path = [&](std::span<stmt *> arm) {
        std::unordered_set<std::string> after = assigned;
        find_held(arm, variables, after, held);
        if (common) {
            std::erase_if(*common, [&](const std::string &name) { return !after.contains(name); });
        } else {
            common = std::move(after);
        }
    };
    for (const stmt *s : body) {
        common.reset();
        std::unordered_set<std::string> read;
        mentioned_by(*s, read);
        for (const std::string &name : read) {
            if (variables.contains(name) && !assigned.contains(name)) {
                held.insert(name);
            }
        }
        if (s->kind == stmt_kind::ASSIGN) {
            if (s->is_variable && !s->index && !s->target_expr && s->field.empty()) {
                assigned.insert(to_lower(s->target));
            }
        } else if (s->kind == stmt_kind::IF_STMT) {
            bool has_else = false;
            for (const if_branch &b : s->branches) {
                path(b.body);
                has_else = has_else || !b.condition;
            }
            if (!has_else) {
                path({});
            }
        } else if (s->kind == stmt_kind::CASE_STMT) {
            for (const case_choice &c : s->cases) {
                path(c.body);
            }
        } else if (s->kind == stmt_kind::FOR_LOOP) {
            std::unordered_set<std::string> inside = assigned; // the range may be empty
            find_held(s->body, variables, inside, held);
        }
        if (common) {
            assigned = std::move(*common);
        }
    }
}

void lowerer::refuse_held_variables(const process_stmt &p,
                                    const std::unordered_set<std::string> &variables)
{
    std::unordered_set<std::string> assigned;
    std::set<std::string> held;
    find_held(p.body, variables, assigned, held);
    for (const variable_decl &v : p.locals) {
        if (held.contains(to_lower(v.name))) {
            report(v.type.line, v.type.column,
                   std::format("--opt state-variable=error: variable '{}' may be read before it "
                               "is assigned, so it holds a value between runs",
                               v.name));
        }
    }
}

void lowerer::reject_dropped_initial_value(const expr &value, std::string_view what,
                                           std::string_view name)
{
    if (!options_.drop_init_values) {
        report(value.line, value.column,
               std::format("{} '{}' has an initial value, which can only be emitted for an "
                           "array; remove it, or give '--opt init-value=drop' to discard it",
                           what, name));
    }
}

void lowerer::lower_array_initial_value(const expr &default_value, const ir::type &t,
                                        std::string_view signal_name, std::vector<ir::expr *> &out)
{
    bool others = default_value.kind == expr_kind::OTHERS_FILL;
    bool positional =
        default_value.kind == expr_kind::ARRAY_AGGREGATE && default_value.choices.empty();
    if (!others && !positional && default_value.kind != expr_kind::ARRAY_AGGREGATE &&
        default_value.kind != expr_kind::RECORD_AGGREGATE) {
        report(default_value.line, default_value.column,
               std::format("'{}'s initial value must be a parenthesized list of literal element "
                           "values, '(v0, v1, ..)', or an '(others => ..)' fill",
                           signal_name));
        return;
    }
    std::unordered_set<std::string> read;
    collect_read_names(default_value, read);
    for (const std::string &path : std::set<std::string>(read.begin(), read.end())) {
        std::string name = path.substr(0, path.find('.'));
        if (symbols_.contains(name) && !local_constants_.contains(name)) {
            report(default_value.line, default_value.column,
                   std::format("'{}'s initial value can't depend on the signal '{}'", signal_name,
                               name));
            return;
        }
    }
    auto literal = [](const expr &e) {
        return e.kind == expr_kind::BIT_LITERAL || e.kind == expr_kind::VECTOR_LITERAL ||
               e.kind == expr_kind::INT_LITERAL;
    };
    // The common, flat shapes are listed element by element; anything else is one SV pattern.
    bool flat = !t.array_left_expr &&
                ((others && literal(*default_value.a)) ||
                 (positional && std::all_of(default_value.args.begin(), default_value.args.end(),
                                            [&](const expr *e) { return literal(*e); })));
    if (!flat) {
        out.push_back(lower_pattern(default_value, t));
        return;
    }
    if (others) {
        ir::expr *fill = lower_expr(*default_value.a);
        for (int i = 0; i < t.array_depth; ++i) {
            out.push_back(fill);
        }
        return;
    }
    if (static_cast<int>(default_value.args.size()) != t.array_depth) {
        report(default_value.line, default_value.column,
               std::format("'{}'s initial value has {} element(s), but its array type has {}",
                           signal_name, default_value.args.size(), t.array_depth));
        return;
    }
    for (expr *el : default_value.args) {
        out.push_back(lower_expr(*el));
    }
}

void lowerer::lower_signal(const signal_decl &s)
{
    std::optional<ir::type> t = lower_subtype(s.type);
    if (!t || !declare_unique(s.name, s.type.line, s.type.column, "signal")) {
        return;
    }
    declare(s.name, *t);
    bool is_kept = s.default_value && !refuses_initial_value(*s.default_value, "signal", s.name);
    if (is_kept && t->array_depth == 0) {
        reject_dropped_initial_value(*s.default_value, "signal", s.name);
    }
    std::vector<ir::expr *> init_values;
    if (is_kept && t->array_depth > 0 && !options_.drop_init_values) {
        lower_array_initial_value(*s.default_value, *t, s.name, init_values);
        if (!init_values.empty() && options_.asic_target) {
            diagnostics_.report(
                hb::common::severity::WARNING,
                {file_name_, s.default_value->line, s.default_value->column},
                std::format("signal '{}' has an initial value; an ASIC target needs a "
                            "vendor memory macro for this (docs/PLAN.md section 6; "
                            "'--target fpga' keeps it as-is)",
                            s.name),
                "INITVAL");
        }
    }
    std::span<ir::expr *> initial = hb::common::make_array<ir::expr *>(arena_, init_values);
    initial_values_[to_lower(s.name)] = initial; // also when empty: it may hide an outer one
    region_->signals.push_back(ir::signal{s.name, *t, initial, s.type.line});
}

// Everything a region declares and does, into the current one. A block only scopes names, so
// its contents join its parent's.
void lowerer::lower_region(const concurrent_region &r, std::vector<type_decl> &all_types)
{
    for (const constant_decl &c : r.constants) {
        lower_constant(c);
    }
    for (const type_decl &t : r.types) {
        lower_type_decl(t);
        all_types.push_back(t);
    }
    for (const signal_decl &s : r.signals) {
        lower_signal(s);
    }
    for (const concurrent_assign &a : r.assigns) {
        lower_concurrent_assign(a, region_->assigns);
    }
    for (const process_stmt &p : r.processes) {
        ir::process proc;
        if (lower_process(p, proc, process_index_)) {
            proc.line = p.line;
            region_->processes.push_back(proc);
            std::vector<std::tuple<std::string_view, int, int>> driven;
            collect_signal_assign_sites(p.body, driven);
            std::unordered_set<std::string> seen_in_this_process;
            for (const auto &[name, line, column] : driven) {
                if (seen_in_this_process.insert(to_lower(name)).second) {
                    note_driver_site(name, line, column);
                }
            }
        }
        ++process_index_;
    }
    for (const instance_decl &inst : r.instances) {
        instance_decl renamed = inst;
        if (!label_prefix_.empty()) {
            renamed.label = arena_string(label_prefix_ + std::string(inst.label));
        }
        if (std::optional<ir::instance> lowered = lower_instance(renamed)) {
            lowered->line = inst.line;
            region_->instances.push_back(*lowered);
        }
    }
    if (!options_.drop_asserts) {
        for (const concurrent_assert &a : r.asserts) {
            region_->processes.push_back(lower_concurrent_assert(a));
        }
    }
    for (const block_decl &b : r.blocks) {
        lower_region(b, all_types);
    }
    for (const for_generate_decl &g : r.for_generates) {
        lower_for_generate(g, all_types);
    }
    for (const if_generate_decl &g : r.if_generates) {
        lower_if_generate(g, all_types);
    }
}

void lowerer::lower_concurrent_assign(const concurrent_assign &a,
                                      std::vector<ir::concurrent_assign> &out)
{
    target_selector sel =
        lower_target_selector(a.target, a.index, a.field, a.target_expr, a.line, a.column);
    // The target's own type picks the right literal reading for the value (see lower_expr_as).
    std::optional<ir::type> target_type =
        assignment_type(a.target, a.index, a.field, a.target_expr);
    if (target_type) {
        require_array_value(*a.value, *target_type);
    }
    ir::expr *value = target_type ? lower_expr_as(*a.value, *target_type) : lower_expr(*a.value);
    out.push_back(ir::concurrent_assign{a.target, sel.index, sel.field, value, sel.whole, a.line});
    // Whole-signal assignments only: see collect_signal_assign_sites on why a part is excluded.
    if (a.field.empty() && !a.index && !a.target_expr) {
        note_driver_site(a.target, a.line, a.column);
    }
}

ir::region lowerer::finish_region(const region_builder &b)
{
    ir::region r;
    r.signals = hb::common::make_array<ir::signal>(arena_, b.signals);
    r.localparams = hb::common::make_array<ir::localparam>(arena_, b.localparams);
    r.assigns = hb::common::make_array<ir::concurrent_assign>(arena_, b.assigns);
    r.processes = hb::common::make_array<ir::process>(arena_, b.processes);
    r.instances = hb::common::make_array<ir::instance>(arena_, b.instances);
    r.generates = hb::common::make_array<ir::generate *>(arena_, b.generates);
    r.width_checks = hb::common::make_array<ir::expr *>(arena_, b.width_checks);
    return r;
}

// Lowers a generate body as an SV block of its own: its declarations are local to it.
ir::region lowerer::lower_generate_scope(const concurrent_region &body,
                                         std::vector<type_decl> &all_types)
{
    auto symbols = symbols_;
    auto spelling = spelling_;
    auto declared = declared_names_;
    auto constants = local_constants_;
    auto variables = variable_names_;
    auto initial = initial_values_;
    region_builder builder;
    region_builder *outer = std::exchange(region_, &builder);
    std::string prefix = std::exchange(label_prefix_, {});
    lower_region(body, all_types);
    region_ = outer;
    label_prefix_ = std::move(prefix);
    symbols_ = std::move(symbols);
    spelling_ = std::move(spelling);
    declared_names_ = std::move(declared);
    local_constants_ = std::move(constants);
    variable_names_ = std::move(variables);
    initial_values_ = std::move(initial);
    return finish_region(builder);
}

void lowerer::add_generate(std::string_view label, std::vector<ir::generate_arm> &arms)
{
    auto *node = arena_.make<ir::generate>();
    node->label = label;
    node->arms = hb::common::make_array<ir::generate_arm>(arena_, arms);
    region_->generates.push_back(node);
}

// A 'for' generate the converter can't unroll: its variable is a genvar.
void lowerer::lower_generic_for_generate(const for_generate_decl &g,
                                         std::vector<type_decl> &all_types)
{
    std::string label = label_prefix_ + std::string(g.label);
    if (!declare_unique(arena_string(label), g.line, g.column, "generate")) {
        return;
    }
    auto *node = arena_.make<ir::generate>();
    node->label = arena_string(label);
    node->line = g.line;
    node->genvar = g.var_name;
    node->ascending = g.ascending;
    node->first = lower_expr(*g.first_bound);
    node->last = lower_expr(*g.second_bound);
    std::string lvar = to_lower(g.var_name);
    auto shadowed = symbols_.extract(lvar);
    declare(g.var_name, ir::type{32, true, {}, 0, {}, {}});
    bool added = symbolic_loops_.insert(lvar).second;
    std::vector<ir::generate_arm> arms{{nullptr, lower_generate_scope(g.body, all_types)}};
    node->arms = hb::common::make_array<ir::generate_arm>(arena_, arms);
    if (added) {
        symbolic_loops_.erase(lvar);
    }
    symbols_.erase(lvar);
    if (shadowed) {
        symbols_.insert(std::move(shadowed));
    }
    region_->generates.push_back(node);
}

// Unrolls a for-generate. An iteration that declares something gets its own block; otherwise
// its statements join the parent, instance labels prefixed to keep them apart.
void lowerer::lower_for_generate(const for_generate_decl &g, std::vector<type_decl> &all_types)
{
    // A generic bound keeps the loop, so that every parameter value builds its own hardware.
    if (depends_on_generic(*g.first_bound) || depends_on_generic(*g.second_bound)) {
        lower_generic_for_generate(g, all_types);
        return;
    }
    std::optional<long long> first =
        fold_const_expr(*g.first_bound, constant_scope(), eval_context());
    std::optional<long long> second =
        fold_const_expr(*g.second_bound, constant_scope(), eval_context());
    if (!first || !second) {
        const expr &bound = first ? *g.second_bound : *g.first_bound;
        report(bound.line, bound.column, "a for-generate's bound must fold at conversion time");
        return;
    }
    std::string lvar = to_lower(g.var_name);
    std::optional<long long> previous;
    if (auto it = loop_vars_.find(lvar); it != loop_vars_.end()) {
        previous = it->second;
    }
    const concurrent_region &body = g.body;
    bool declares = !body.signals.empty() || !body.constants.empty();
    long long step = g.ascending ? 1 : -1;
    for (long long i = *first; g.ascending ? i <= *second : i >= *second; i += step) {
        loop_vars_[lvar] = i;
        std::string name = std::format("{}{}_{}", label_prefix_, g.label, i < 0 ? -i : i);
        if (declares) {
            std::vector<ir::generate_arm> arms{{nullptr, lower_generate_scope(body, all_types)}};
            add_generate(arena_string(name), arms);
        } else {
            std::string outer = std::exchange(label_prefix_, name + "_");
            lower_region(body, all_types);
            label_prefix_ = std::move(outer);
        }
    }
    if (previous) {
        loop_vars_[lvar] = *previous;
    } else {
        loop_vars_.erase(lvar);
    }
}

// A condition that depends on a generic stays an SV 'generate if', so every parameter value
// gets its own hardware. Any other is settled here, and only the taken branch is lowered.
void lowerer::lower_if_generate(const if_generate_decl &g, std::vector<type_decl> &all_types)
{
    bool parameterized =
        std::any_of(g.branches.begin(), g.branches.end(), [&](const if_generate_branch &b) {
            return b.condition && depends_on_generic(*b.condition);
        });
    std::string label = label_prefix_ + std::string(g.label);
    if (!parameterized) {
        for (const if_generate_branch &branch : g.branches) {
            if (branch.condition) {
                std::optional<long long> value =
                    fold_const_expr(*branch.condition, constant_scope(), eval_context());
                if (!value) {
                    report(branch.condition->line, branch.condition->column,
                           "an if-generate condition must fold, at conversion time, from "
                           "literals, constants, generics, loop variables and functions");
                    return;
                }
                if (*value == 0) {
                    continue;
                }
            }
            if (!branch.body.signals.empty() || !branch.body.constants.empty()) {
                std::vector<ir::generate_arm> arms{
                    {nullptr, lower_generate_scope(branch.body, all_types)}};
                add_generate(arena_string(label), arms);
            } else {
                std::string outer = std::exchange(label_prefix_, label + "_");
                lower_region(branch.body, all_types);
                label_prefix_ = std::move(outer);
            }
            return;
        }
        return;
    }

    if (!declare_unique(arena_string(label), g.line, g.column, "generate")) {
        return;
    }
    // Only the arm that the known generic values select can conflict with drivers outside.
    auto before = driver_sites_;
    auto after = driver_sites_;
    bool selected = false;
    bool unknown = false;
    std::vector<ir::generate_arm> arms;
    for (const if_generate_branch &branch : g.branches) {
        ir::expr *condition = branch.condition ? lower_expr(*branch.condition) : nullptr;
        bool active = !selected && !unknown;
        if (branch.condition) {
            std::optional<long long> value =
                fold_const_expr(*branch.condition, constant_scope(), eval_context());
            unknown = unknown || !value;
            active = active && value && *value != 0;
        }
        driver_sites_ = before;
        // Instances of an arm that is certainly left out say nothing about generic values.
        bool was_left_out = left_out_;
        left_out_ = left_out_ || (!unknown && !active);
        arms.push_back({condition, lower_generate_scope(branch.body, all_types)});
        left_out_ = was_left_out;
        if (active) {
            selected = true;
            after = driver_sites_;
        }
    }
    driver_sites_ = std::move(after);
    add_generate(arena_string(label), arms);
}

ir::stmt *lowerer::lower_local_initializer(const variable_decl &v, const ir::type &t)
{
    auto *node = arena_.make<ir::stmt>();
    node->kind = ir::stmt_kind::ASSIGN;
    node->target = v.name;
    node->is_variable = true;
    node->value = lower_expr_as(*v.default_value, t);
    return node;
}

std::optional<ir::type> lowerer::slice_type(const expr &e)
{
    std::optional<ir::type> t = prefix_type(*e.a);
    const_eval_context context = eval_context();
    if (unconstrained_param_width_) {
        context.unconstrained_names = &unconstrained_param_width_->first;
        context.unconstrained_width = unconstrained_width();
    }
    constant_view scope = constant_scope();
    std::optional<long long> first = fold_const_expr(*e.b, scope, context);
    std::optional<long long> second = fold_const_expr(*e.c, scope, context);
    if (t && (!first || !second) && (depends_on_generic(*e.b) || depends_on_generic(*e.c))) {
        first = 1; // symbolic only: the number is never used
        second = 0;
    }
    if (!t || !first || !second) {
        return std::nullopt;
    }
    t->width = static_cast<int>(std::abs(*first - *second)) + 1;
    t->low = 0;
    t->is_vector = true;
    t->width_hi_expr = nullptr;
    t->width_lo_expr = nullptr;
    if (depends_on_generic(*e.b) || depends_on_generic(*e.c)) {
        t->width_expr = "generic"; // only ever tested for emptiness, never emitted
        const expr &high = e.slice_ascending ? *e.c : *e.b;
        const expr &low = e.slice_ascending ? *e.b : *e.c;
        t->width_hi_expr = binary_node(ir::binary_op::SUB, lower_expr(high), lower_expr(low));
        t->width_lo_expr = int_literal(0);
    }
    return t;
}

std::optional<ir::type> lowerer::prefix_type(const expr &e)
{
    auto element_of = [](ir::type t) -> std::optional<ir::type> {
        if (t.array_depth > 0) {
            t.array_depth = 0;
            return t;
        }
        if (!t.enum_type_name.empty() || !t.record_type_name.empty() ||
            (t.width <= 1 && !t.is_vector && t.width_expr.empty() && !t.is_string)) {
            return std::nullopt;
        }
        ir::type bit;
        bit.is_char = t.is_string;
        bit.width = t.is_string ? 8 : 1;
        return bit;
    };
    switch (e.kind) {
    case expr_kind::NAME: {
        const ir::type *t = lookup(e.text);
        return t ? std::optional<ir::type>(*t) : std::nullopt;
    }
    case expr_kind::CALL: {
        const ir::type *t = lookup(e.callee);
        return t && e.args.size() == 1 ? element_of(*t) : std::nullopt;
    }
    case expr_kind::INDEXED: {
        std::optional<ir::type> t = prefix_type(*e.a);
        return t && e.a->kind != expr_kind::SLICE_READ ? element_of(*t) : std::nullopt;
    }
    case expr_kind::FIELD: {
        std::optional<ir::type> base = prefix_type(*e.a);
        if (!base || base->record_type_name.empty() || base->array_depth > 0) {
            return std::nullopt;
        }
        auto record = record_types_.find(to_lower(base->record_type_name));
        if (record == record_types_.end()) {
            return std::nullopt;
        }
        for (const auto &[field_lname, field_name, field_type] : record->second.fields) {
            if (field_lname == to_lower(e.text)) {
                return field_type;
            }
        }
        return std::nullopt;
    }
    case expr_kind::SLICE_READ:
        return slice_type(e);
    default:
        return std::nullopt;
    }
}

ir::expr *lowerer::bit_range(ir::expr *value, int hi, int lo)
{
    if (value->kind == ir::expr_kind::SIGNED_CAST) {
        value = value->a; // a part-select is unsigned either way
    }
    int offset = 0;
    if (value->kind == ir::expr_kind::SLICE) {
        offset = value->slice_lo;
        value = value->a;
    }
    auto *node = arena_.make<ir::expr>();
    node->kind = ir::expr_kind::SLICE;
    node->a = value;
    node->slice_hi = hi + offset;
    node->slice_lo = lo + offset;
    return node;
}

std::string_view lowerer::unvalued_generic_in(const expr &e) const
{
    if (e.kind == expr_kind::NAME) {
        std::string lname = to_lower(e.text);
        if (auto it = generics_.find(lname); it != generics_.end()) {
            return it->second.value ? std::string_view{} : it->second.name;
        }
        auto local = local_constants_.find(lname);
        bool unvalued = local != local_constants_.end() && !local->second.value &&
                        local->second.generic_dependent;
        return unvalued ? local->second.name : std::string_view{};
    }
    for (const expr *child : {e.a, e.b, e.c}) {
        if (child) {
            if (std::string_view name = unvalued_generic_in(*child); !name.empty()) {
                return name;
            }
        }
    }
    for (const expr *arg : e.args) {
        if (std::string_view name = unvalued_generic_in(*arg); !name.empty()) {
            return name;
        }
    }
    return {};
}

void lowerer::require_at_elaboration(ir::expr *condition, int line, int column)
{
    if (checked_sites_.insert(std::format("{}:{}", line, column)).second) {
        elaboration_checks_.push_back(condition);
    }
}

void lowerer::require_bound(ir::expr *bound, long long value, int line, int column)
{
    auto *expected = arena_.make<ir::expr>();
    expected->kind = ir::expr_kind::INT_CONST;
    expected->text = arena_string(std::to_string(value));
    auto *equal = arena_.make<ir::expr>();
    equal->kind = ir::expr_kind::BINARY;
    equal->bop = ir::binary_op::EQ;
    equal->a = bound;
    equal->b = expected;
    require_at_elaboration(equal, line, column);
}

void lowerer::observe_instance_generics(const instance_decl &inst,
                                        std::span<const ir::connection> generics)
{
    if (!options_.observed_generics || left_out_ || generics.size() != inst.generic_map.size()) {
        return;
    }
    auto &seen = (*options_.observed_generics)[to_lower(inst.entity_name)];
    for (std::size_t i = 0; i < generics.size(); ++i) {
        std::optional<long long> value =
            fold_const_expr(*inst.generic_map[i].actual, constant_scope(), eval_context());
        auto [it, inserted] = seen.emplace(to_lower(generics[i].name), value);
        if (!inserted && it->second != value) {
            it->second = std::nullopt;
        }
    }
}

bool uses_real_math(const expr &e)
{
    if (e.kind == expr_kind::CALL && to_lower(e.callee) == "integer") {
        return true;
    }
    for (const expr *child : {e.a, e.b, e.c}) {
        if (child && uses_real_math(*child)) {
            return true;
        }
    }
    return std::any_of(e.args.begin(), e.args.end(),
                       [](const expr *arg) { return uses_real_math(*arg); });
}

const_eval_context lowerer::eval_context() const
{
    auto bounds = [this](const std::string &name,
                         const std::string &attribute) -> std::optional<long long> {
        const ir::type *t = find_symbol(name);
        return t ? type_bound(*t, attribute) : std::nullopt;
    };
    auto prefix_bounds = [this](const expr &prefix,
                                const std::string &attribute) -> std::optional<long long> {
        // Only reads types, but shares prefix_type with lowering, which can declare constants.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): prefix_type only reads here
        std::optional<ir::type> t = const_cast<lowerer *>(this)->prefix_type(prefix);
        return t ? type_bound(*t, attribute) : std::nullopt;
    };
    return {nullptr, 0, &constant_functions_, bounds, prefix_bounds};
}

constant_view lowerer::constant_scope() const
{
    // Innermost first; a generic or local constant without a value falls through to the next.
    return constant_view([this](const std::string &name) -> std::optional<long long> {
        if (auto it = loop_vars_.find(name); it != loop_vars_.end()) {
            return it->second;
        }
        if (auto it = local_constants_.find(name);
            it != local_constants_.end() && it->second.value) {
            return it->second.value;
        }
        if (auto it = generics_.find(name); it != generics_.end() && it->second.value) {
            return it->second.value;
        }
        if (auto it = scalar_param_values_.find(name); it != scalar_param_values_.end()) {
            return it->second;
        }
        auto it = constants_.find(name);
        return it != constants_.end() ? std::optional<long long>(it->second) : std::nullopt;
    });
}

bool lowerer::depends_on_generic(const expr &e) const
{
    if (e.kind == expr_kind::ATTRIBUTE && !e.a) {
        const ir::type *t = find_symbol(to_lower(e.text));
        if (t && (!t->width_expr.empty() || t->array_left_expr)) {
            return true;
        }
    }
    if (e.kind == expr_kind::NAME) {
        std::string lname = to_lower(e.text);
        auto local = local_constants_.find(lname);
        return generics_.contains(lname) || symbolic_loops_.contains(lname) ||
               (local != local_constants_.end() && local->second.generic_dependent);
    }
    if (e.kind == expr_kind::CALL) {
        auto local = local_constants_.find(to_lower(e.callee));
        if (local != local_constants_.end() && local->second.generic_dependent) {
            return true;
        }
    }
    // An architecture's own function may read a generic in its body, so assume it does.
    if (e.kind == expr_kind::CALL && !generics_.empty() &&
        local_function_names_.contains(to_lower(e.callee))) {
        return true;
    }
    for (const expr *child : {e.a, e.b, e.c}) {
        if (child && depends_on_generic(*child)) {
            return true;
        }
    }
    return std::any_of(e.args.begin(), e.args.end(),
                       [this](const expr *arg) { return depends_on_generic(*arg); });
}

// A constant of an unconstrained array type takes its length from a positional value.
std::optional<ir::type> lowerer::constant_type(const constant_decl &c)
{
    auto array = array_types_.find(to_lower(c.type.name));
    if (array != array_types_.end() && array->second.unconstrained && !c.type.has_constant_range &&
        c.value->kind == expr_kind::ARRAY_AGGREGATE && c.value->choices.empty()) {
        return array_of(array->second, 0, static_cast<int>(c.value->args.size()) - 1);
    }
    return lower_subtype(c.type);
}

void lowerer::lower_constant(const constant_decl &c)
{
    std::optional<ir::type> t = constant_type(c);
    if (!t) {
        return;
    }
    if (t->is_string || t->is_char) {
        report(c.line, c.column,
               std::format("constant '{}' has a 'string' or 'character' type, which isn't "
                           "supported for a constant yet",
                           c.name));
        return;
    }
    std::string ltype = to_lower(c.type.name);
    bool is_scalar_number =
        ltype == "integer" || ltype == "natural" || ltype == "positive" || ltype == "boolean";
    std::optional<long long> value;
    if (is_scalar_number) {
        value = fold_const_expr(*c.value, constant_scope(), eval_context());
        // One built on a generic with no value stays symbolic; using it for structure errors.
        if (!value && unvalued_generic_in(*c.value).empty()) {
            report(
                c.line, c.column,
                std::format("constant '{}''s value can't be evaluated at conversion time", c.name));
            return;
        }
    }
    ir::expr *lowered = lower_expr_as(*c.value, *t);
    if (lowered->kind == ir::expr_kind::BIT_VECTOR_CONST && t->width_expr.empty() &&
        static_cast<int>(lowered->text.size()) != t->width) {
        report(c.line, c.column,
               std::format("constant '{}' is {} bits wide, but its value has {}", c.name, t->width,
                           lowered->text.size()));
        return;
    }
    if (!declare_unique(c.name, c.line, c.column, "constant")) {
        return;
    }
    declare(c.name, *t);
    bool dependent = !t->width_expr.empty() || depends_on_generic(*c.value);
    local_constants_[to_lower(c.name)] = local_constant{c.name, value, dependent};
    region_->localparams.push_back(
        ir::localparam{c.name, *t, lowered, functions_out_.size(), c.line});
}

void lowerer::collect_types(std::span<const type_decl> types, std::vector<ir::enum_type> &enums,
                            std::vector<ir::record_type> &records)
{
    // Walked from the declarations, not the maps, whose order isn't deterministic: the same input
    // and options must give byte-identical output (docs/PLAN.md section 1).
    for (const type_decl &t : types) {
        if (auto it = enum_types_.find(to_lower(t.name)); it != enum_types_.end()) {
            enums.push_back(ir::enum_type{
                it->second.name, it->second.width,
                hb::common::make_array<std::string_view>(arena_, it->second.literal_spellings)});
        }
        if (auto it = record_types_.find(to_lower(t.name)); it != record_types_.end()) {
            std::vector<ir::record_field> fields;
            for (const auto &[field_lname, field_name, field_type] : it->second.fields) {
                fields.push_back(ir::record_field{field_name, field_type});
            }
            records.push_back(ir::record_type{
                it->second.name, hb::common::make_array<ir::record_field>(arena_, fields),
                it->second.after_localparams, it->second.after_functions});
        }
    }
}

bool lowerer::is_package_type(std::string_view name) const
{
    std::string lname = to_lower(name);
    return std::any_of(visible_types_.begin(), visible_types_.end(),
                       [&](const type_decl &t) { return to_lower(t.name) == lname; });
}

ir::type_package *lowerer::run_package_types(std::string_view name,
                                             std::span<const type_decl> types)
{
    for (const type_decl &t : types) {
        lower_type_decl(t);
    }
    std::vector<ir::enum_type> enums;
    std::vector<ir::record_type> records;
    collect_types(types, enums, records);
    if (!ok_) {
        return nullptr;
    }
    auto *out = arena_.make<ir::type_package>();
    out->name = name;
    out->enum_types = hb::common::make_array<ir::enum_type>(arena_, enums);
    out->record_types = hb::common::make_array<ir::record_type>(arena_, records);
    return out;
}

// A bit, vector or string generic: an SV parameter of that type. Its value never decides
// structure here, so only its declaration and default are needed.
void lowerer::lower_typed_generic(const generic_decl &g, std::vector<ir::generic> &out)
{
    ir::generic result;
    result.name = g.name;
    bool is_string = to_lower(g.type.name) == "string";
    std::optional<ir::type> t = ir::type{};
    if (is_string) {
        t->is_string = true;
    } else {
        t = lower_subtype(g.type);
    }
    if (!t || !declare_unique(g.name, g.line, g.column, "generic")) {
        return;
    }
    result.is_string = is_string;
    result.is_typed = !is_string;
    result.kind = *t;
    if (g.default_value) {
        result.default_expr = is_string ? lower_string_literal(*g.default_value)
                                        : lower_expr_as(*g.default_value, *t);
    }
    declare(g.name, *t);
    generics_[to_lower(g.name)] = generic_info{g.name, std::nullopt};
    out.push_back(result);
}

// An integer or boolean generic; 'fold_scope' gains its value, for later defaults to use.
void lowerer::lower_generic(const generic_decl &g, const entity_decl &entity,
                            constant_table &fold_scope, std::vector<ir::generic> &generics_out)
{
    std::string ltype = to_lower(g.type.name);
    bool is_boolean_generic = ltype == "boolean";
    if (ltype == "string" || is_vector_family_type_name(ltype) || ltype == "std_logic" ||
        ltype == "std_ulogic" || ltype == "bit") {
        lower_typed_generic(g, generics_out);
        return;
    }
    if (ltype != "integer" && ltype != "natural" && ltype != "positive" && !is_boolean_generic) {
        report(g.line, g.column,
               std::format("generic '{}' has type '{}', which isn't supported for a generic",
                           g.name, g.type.name));
        return;
    }
    std::string lname = to_lower(g.name);
    std::optional<long long> folded;
    ir::expr *default_expr = nullptr;
    if (g.default_value) {
        folded = fold_const_expr(*g.default_value, fold_scope);
        if (!folded && !depends_on_generic(*g.default_value)) {
            report(g.line, g.column,
                   std::format("generic '{}''s default value must be a literal, another "
                               "already-declared constant or generic, or +, -, *, / between "
                               "them (this is not general constant folding)",
                               g.name));
            return;
        }
        // 'integer(<real math>)' has no SV form here yet, so it stays the folded number.
        if (depends_on_generic(*g.default_value) && !(folded && uses_real_math(*g.default_value))) {
            default_expr = lower_expr(*g.default_value);
        }
    }
    if (!declare_unique(g.name, g.line, g.column, "generic")) {
        return;
    }
    std::string_view default_text =
        folded ? arena_string(std::to_string(*folded)) : std::string_view{};
    // What instances pass decides structure; the emitted default stays the source's own.
    std::optional<long long> value = folded;
    if (options_.instance_generics) {
        auto entry = options_.instance_generics->find(to_lower(entity.name));
        if (entry != options_.instance_generics->end()) {
            if (auto it = entry->second.find(lname); it != entry->second.end() && it->second) {
                value = it->second;
            }
        }
    }
    generics_[lname] = generic_info{g.name, value};
    if (value) {
        fold_scope[lname] = *value;
    }
    generics_out.push_back(
        ir::generic{g.name, default_text, default_expr, is_boolean_generic, false, false, {}});
}

void lowerer::lower_declarations(const architecture_decl &architecture)
{
    // A used package's types and functions (docs/CHECKLIST.md M4's "NEORV32 whole core") are
    // lowered first, as if declared locally, through the same lower_type_decl/lower_function_decl
    // the architecture's own use right below.
    for (const type_decl &t : visible_types_) {
        lower_type_decl(t);
    }
    for (const function_decl &f : visible_functions_) {
        constant_functions_[to_lower(f.name)] = &f;
    }
    for (const function_decl &f : architecture.functions) {
        constant_functions_[to_lower(f.name)] = &f;
        local_function_names_.insert(to_lower(f.name));
    }
    for (const function_decl &f : visible_functions_) {
        if (std::optional<ir::function> fn = lower_function_decl(f)) {
            functions_out_.push_back(*fn);
        }
    }
    for (const component_decl &c : visible_components_) {
        lower_component_decl(c);
    }

    // Constants, types and functions may each use an earlier one of the others, so they are
    // lowered in source order.
    std::size_t next_type = 0;
    std::size_t next_function = 0;
    auto lower_declarations_before = [&](int line) {
        while (true) {
            bool type_due =
                next_type < architecture.types.size() && architecture.types[next_type].line < line;
            bool function_due = next_function < architecture.functions.size() &&
                                architecture.functions[next_function].line < line;
            if (type_due && (!function_due || architecture.types[next_type].line <=
                                                  architecture.functions[next_function].line)) {
                lower_type_decl(architecture.types[next_type++]);
            } else if (function_due) {
                const function_decl &f = architecture.functions[next_function++];
                if (std::optional<ir::function> fn = lower_function_decl(f)) {
                    functions_out_.push_back(*fn);
                }
            } else {
                return;
            }
        }
    };
    for (const constant_decl &c : architecture.constants) {
        lower_declarations_before(c.line);
        lower_constant(c);
    }
    lower_declarations_before(std::numeric_limits<int>::max());
    for (const component_decl &c : architecture.components) {
        lower_component_decl(c);
    }
}

void lowerer::lower_port(const port_decl &p, std::vector<ir::port> &ports)
{
    std::optional<ir::type> t = lower_subtype(p.type);
    ir::port_dir dir = ir::port_dir::INPUT;
    bool mode_ok = true;
    switch (p.mode) {
    case port_mode::IN_MODE:
        dir = ir::port_dir::INPUT;
        break;
    case port_mode::OUT_MODE:
        dir = ir::port_dir::OUTPUT;
        break;
    case port_mode::INOUT_MODE:
        dir = ir::port_dir::INOUT;
        break;
    case port_mode::BUFFER_MODE:
    case port_mode::LINKAGE_MODE:
        report(p.type.line, p.type.column,
               "'buffer' and 'linkage' ports are not supported until later milestones");
        mode_ok = false;
        break;
    }
    if (t && !t->enum_type_name.empty() && !is_package_type(t->enum_type_name)) {
        report(p.type.line, p.type.column,
               std::format("port '{}' has an enumeration type declared in this "
                           "architecture: a port's type must come from a package",
                           p.name));
        return;
    }
    if (t && !t->record_type_name.empty() && !is_package_type(t->record_type_name)) {
        report(p.type.line, p.type.column,
               std::format("port '{}' has a record type declared in this architecture: "
                           "a port's type must come from a package",
                           p.name));
        return;
    }
    if (t && (t->is_string || t->is_char)) {
        report(p.type.line, p.type.column,
               std::format("port '{}' can't have VHDL's 'string' or 'character' type: these "
                           "exist only to build 'report'/'assert' message text, with no "
                           "synthesizable hardware meaning as a port",
                           p.name));
        return;
    }
    if (!t || !mode_ok) {
        return;
    }
    if (!declare_unique(p.name, p.type.line, p.type.column, "port")) {
        return;
    }
    declare(p.name, *t);
    if (p.default_value && dir != ir::port_dir::INPUT &&
        !refuses_initial_value(*p.default_value, "port", p.name) && !options_.drop_init_values) {
        report(p.type.line, p.type.column,
               std::format("port '{}' has an initial value, which isn't emitted; remove it, "
                           "or give '--opt init-value=drop' to discard it",
                           p.name));
    } else if (p.default_value && dir == ir::port_dir::INPUT) {
        diagnostics_.report(
            hb::common::severity::WARNING, {file_name_, p.type.line, p.type.column},
            std::format("input port '{}''s default is applied to instances converted here, "
                        "but the SV module has none: hand-written instances must connect it",
                        p.name),
            "PORTDEFAULT");
    }
    ports.push_back(ir::port{p.name, dir, *t, p.type.line});
}

// A shared variable is storage like a signal; only ':=' vs '<=' assignment differs.
// Marking it in variable_names_ (never unmarked) exempts its reads from shadowing
// (lower_comb_process), so reads always see the latest write.
void lowerer::lower_shared_variable(const shared_variable_decl &v)
{
    std::optional<ir::type> t = lower_subtype(v.type);
    if (!t) {
        return;
    }
    if (!declare_unique(v.name, v.type.line, v.type.column, "shared variable")) {
        return;
    }
    declare(v.name, *t);
    variable_names_.insert(to_lower(v.name));
    if (options_.refuse.shared_variables) {
        report(v.type.line, v.type.column,
               std::format("--opt shared-var=error: '{}' is a shared variable", v.name));
    }
    bool is_kept =
        v.default_value && !refuses_initial_value(*v.default_value, "shared variable", v.name);
    if (is_kept && t->array_depth == 0) {
        reject_dropped_initial_value(*v.default_value, "shared variable", v.name);
    }
    std::vector<ir::expr *> init_values;
    if (is_kept && t->array_depth > 0 && !options_.drop_init_values) {
        lower_array_initial_value(*v.default_value, *t, v.name, init_values);
        if (!init_values.empty() && options_.asic_target) {
            diagnostics_.report(
                hb::common::severity::WARNING,
                {file_name_, v.default_value->line, v.default_value->column},
                std::format("shared variable '{}' has an initial value; an ASIC target "
                            "needs a vendor memory macro for this (docs/PLAN.md section "
                            "6; '--target fpga' keeps it as-is)",
                            v.name),
                "INITVAL");
        }
    }
    region_->signals.push_back(
        ir::signal{v.name, *t, hb::common::make_array<ir::expr *>(arena_, init_values)});
}

// Checked once, module-wide. declared_names_ filters out a
// typo'd/undeclared target (already its own error). Sorted since
// an unordered_map's own order isn't deterministic.
void lowerer::check_single_drivers()
{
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
        return std::tie(a.second_line, a.second_column, a.display_name) <
               std::tie(b.second_line, b.second_column, b.display_name);
    });
    for (const multi_driver_violation &v : violations) {
        report(v.second_line, v.second_column,
               std::format("'{}' has {} drivers (a concurrent assignment or a process each "
                           "count as one, however many statements inside write to it); real "
                           "hardware allows exactly one, with no resolution function supported "
                           "here -- the first driver is at line {}",
                           v.display_name, v.count, v.first_line));
    }
}

ir::module *lowerer::run(const entity_decl &entity, const architecture_decl &architecture)
{
    // Generics first: declarations below may size themselves from one (resolve_vector_width),
    // so generics_ must be populated first. `fold_scope` gains each generic as it folds, so a
    // later default may reference an earlier one, as VHDL allows.
    constant_table fold_scope = constants_;
    std::vector<ir::generic> generics_out;
    for (const generic_decl &g : entity.generics) {
        std::size_t before = generics_out.size();
        lower_generic(g, entity, fold_scope, generics_out);
        if (generics_out.size() > before) {
            generics_out.back().line = g.line;
        }
    }

    lower_declarations(architecture);

    std::vector<ir::port> ports;
    for (const port_decl &p : entity.ports) {
        lower_port(p, ports);
    }

    for (const shared_variable_decl &v : architecture.shared_variables) {
        lower_shared_variable(v);
    }

    std::vector<type_decl> all_types(visible_types_.begin(), visible_types_.end());
    all_types.insert(all_types.end(), architecture.types.begin(), architecture.types.end());
    // The architecture's constants and types were lowered above, in source order.
    concurrent_region body = static_cast<const concurrent_region &>(architecture);
    body.constants = {};
    body.types = {};
    std::unordered_set<std::string> variables;
    note_variables(body, false, variables);
    lower_region(body, all_types);

    check_single_drivers();

    if (!ok_) {
        return nullptr;
    }

    // A used package's types live in its own SV package, so only local ones are declared here.
    std::vector<ir::enum_type> enum_types_out;
    std::vector<ir::record_type> record_types_out;
    collect_types(std::span(all_types).subspan(visible_types_.size()), enum_types_out,
                  record_types_out);

    auto *out = arena_.make<ir::module>();
    static_cast<ir::region &>(*out) = finish_region(root_);
    out->name = entity.name;
    out->line = entity.line;
    out->architecture_line = architecture.line;
    out->generics = hb::common::make_array<ir::generic>(arena_, generics_out);
    out->ports = hb::common::make_array<ir::port>(arena_, ports);
    out->enum_types = hb::common::make_array<ir::enum_type>(arena_, enum_types_out);
    out->record_types = hb::common::make_array<ir::record_type>(arena_, record_types_out);
    out->functions = hb::common::make_array<ir::function>(arena_, functions_out_);
    out->elaboration_checks = hb::common::make_array<ir::expr *>(arena_, elaboration_checks_);
    return out;
}

} // namespace

bool fold_package_constants(hb::common::diagnostic_engine &diagnostics,
                            const std::string &file_name, const package_decl &decl,
                            const package_body *body, constant_table &out,
                            record_constant_table &out_records, vector_constant_table &out_vectors)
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
                hb::common::severity::ERROR, {file_name, c.line, c.column},
                std::format("deferred constant '{}' has no value in the package body", c.name));
            ok = false;
            continue;
        }
        if (value_expr->kind == expr_kind::RECORD_AGGREGATE) {
            // Not folded here: only lower() (run on the architecture that references this constant)
            // has the record type's fields resolved, which this package-scoped function never
            // builds.
            out_records[to_lower(c.name)] = {c.type.name, value_expr};
            continue;
        }
        std::string ltype = to_lower(c.type.name);
        bool integer = ltype == "integer" || ltype == "natural" || ltype == "positive";
        if (!integer) {
            // Kept to be declared where used. A boolean must be one bit there: as a bare integer
            // it would widen the expression around it, and SV's '~' of that isn't 'not'.
            constant_decl kept = c;
            kept.value =
                const_cast<expr *>(value_expr); // NOLINT(cppcoreguidelines-pro-type-const-cast)
            out_vectors[to_lower(c.name)] = kept;
            if (ltype != "boolean") {
                continue;
            }
        }
        std::optional<long long> value = fold_const_expr(*value_expr, out);
        if (!value) {
            diagnostics.report(
                hb::common::severity::ERROR, {file_name, c.line, c.column},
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
        sig.name = e->name;
        for (const generic_decl &g : e->generics) {
            sig.generic_names.push_back(g.name);
        }
        for (const port_decl &p : e->ports) {
            sig.port_names.push_back(p.name);
            sig.ports.push_back(&p);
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
                  std::span<const component_decl> visible_components,
                  const vector_constant_table &visible_vector_constants)
{
    lowerer l(arena, diagnostics, file_name, visible_constants, entities, options, visible_types,
              visible_functions, visible_record_constants, visible_components,
              visible_vector_constants);
    return l.run(entity, architecture);
}

ir::type_package *lower_package_types(hb::common::arena &arena,
                                      hb::common::diagnostic_engine &diagnostics,
                                      const std::string &file_name, std::string_view name,
                                      std::span<const type_decl> types,
                                      const constant_table &constants)
{
    const entity_registry no_entities;
    const record_constant_table no_record_constants;
    const vector_constant_table no_vector_constants;
    lowerer l(arena, diagnostics, file_name, constants, no_entities, {}, {}, {},
              no_record_constants, {}, no_vector_constants);
    return l.run_package_types(name, types);
}

} // namespace hb::vhdl
