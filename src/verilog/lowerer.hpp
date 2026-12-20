// lowerer.hpp - the state shared by the lower_*.cpp files; nothing else includes it.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "verilog/amount.hpp"
#include "verilog/lower.hpp"

namespace hb::verilog
{

class binding;

struct expression_type {
    amount width = constant_amount(1);
    bool is_signed = false;
};

enum class symbol_kind {
    NET,
    VARIABLE, // 'reg' or 'integer'
    PARAMETER,
    LOCALPARAM,
};

struct symbol {
    symbol_kind kind = symbol_kind::NET;
    std::string_view name;
    location loc;
    direction dir = direction::NONE;
    bool is_signed = false;
    bool is_vector = false; // declared with a range
    bool is_memory = false;
    bool is_integer = false; // a constant that is a VHDL integer
    bool is_implicit = false;
    bool has_body_declaration = false; // a port may be declared twice: direction, then 'reg'
    bool is_temporary = false;         // a variable made for a task or function
    bool is_unrolled = false;          // a loop counter with one value in this copy
    bool is_loop_counter = false;      // and, if nothing else uses it, not a signal
    bool is_used = false;
    bool is_vhdl_index = false;   // a counter that a VHDL loop or generate runs through
    hb::ir::expr *tree = nullptr; // such a counter's value, when it isn't the index itself
    amount msb;
    amount lsb;
    amount width = constant_amount(1);
    amount first; // memory bounds as declared
    amount last;
    amount value; // constants
    const expr *init = nullptr;
    // A generate block's 'localparam': its value in names every place in the module can see.
    hb::ir::expr *expansion = nullptr;
    long long wraps_at = 0; // cut to its range in VHDL, which widths don't see: checked if used

    bool is_constant() const
    {
        return kind == symbol_kind::PARAMETER || kind == symbol_kind::LOCALPARAM;
    }
};

// The destination of an assignment: a signal, whole or in part.
struct target {
    symbol *signal = nullptr;
    hb::ir::expr *select = nullptr; // null for the whole signal
    amount width = constant_amount(1);
};

// A non-linear function of parameters that widths depend on, and its value with the defaults.
// The concurrent statements of a module or of one generate branch.
struct region_parts {
    std::vector<hb::ir::signal> signals;
    std::vector<hb::ir::localparam> localparams;
    std::vector<hb::ir::concurrent_assign> assigns;
    std::vector<hb::ir::process> processes;
    std::vector<hb::ir::instance> instances;
    std::vector<hb::ir::generate *> generates;
    std::vector<std::string_view> instance_outputs; // signals an instance drives whole
    std::vector<std::string_view> generate_outputs; // and those a generate drives
};

// The VHDL 'for' that a Verilog one turns into: what it runs over, and the counter inside it.
struct vhdl_loop {
    std::string_view index;
    amount first;
    amount last; // meaningless when 'last_tree' is set
    hb::ir::expr *last_tree = nullptr;
    bool is_ascending = true;
    symbol counter;
};

// What an instance needs to know about one port of the module it instantiates.
struct port_shape {
    amount width = constant_amount(1);
    bool is_signed = false;
    direction dir = direction::INPUT;
};

struct atom {
    hb::ir::expr *tree = nullptr;
    long long value = 0;
};

// What a process assigns, to choose between signals and variables.
struct process_use {
    std::set<std::string_view> blocking;
    std::set<std::string_view> nonblocking;
};

class lowerer
{
  public:
    lowerer(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
            const module_map &modules, const module_decl &module, const lower_options &options);

    hb::ir::module *run();

  private:
    // lower_module.cpp
    void error(location loc, std::string message);
    void warn(location loc, std::string message, std::string_view code);
    int line_of(location loc) const;
    symbol *find(std::string_view name);
    symbol *declare(std::string_view name, location loc, symbol_kind kind);
    std::string_view unique_name(std::string_view base);
    std::string_view keep(std::string_view text);
    // `block` binds the name for a generate block; without it, it is the module's.
    void declare_parameter(const parameter &p, const amount *override_value,
                           binding *block = nullptr);
    void declare_signal(const decl &d);
    long long cut_to_width(const parameter &p, const expression_type &type, amount &value);
    void emit_parameter(const parameter &p, const symbol &s, const amount &value);
    void declare_range(symbol &s, const decl &d);
    hb::ir::type ir_type(const symbol &s);
    void declare_implicit(const expr &e);
    void build_interface(hb::ir::module &m);
    void write_out_header(hb::ir::module &m);
    const hb::ir::expr *without_locals(const hb::ir::expr *e);
    void lower_items(std::span<const item> items);
    void lower_item(const item &it);
    hb::ir::signal signal_of(const symbol &s);
    void lower_continuous(const expr &lhs, const expr &rhs, location loc);
    // lower_initial.cpp
    void lower_initial(const stmt &s);
    void note_counters(const stmt *s);
    void initial_assignment(const stmt &s);
    void initial_loop(const stmt &s);
    void read_memory(const stmt &s);
    std::vector<hb::ir::expr *> &memory_values(const symbol &memory);
    // lower_loop.cpp
    void lower_for(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    void lower_while(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    void lower_repeat(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    bool lower_native_loop(const stmt &s, symbol &counter, std::vector<hb::ir::stmt *> &out,
                           process_use &use);
    template <typename Body> void unroll(const stmt &s, const Body &body);
    symbol *loop_counter(const stmt &s);
    static symbol counter_value(const symbol &counter, long long value);
    bool loop_step(const stmt &s, const expr *&size, bool &is_ascending);
    bool vhdl_loop_for(const stmt &s, const symbol &counter, vhdl_loop &out);
    void count_iterations(const stmt &s, const amount &size, const amount &first,
                          const amount &last, vhdl_loop &out);
    hb::ir::expr *integer_binary(hb::ir::binary_op op, hb::ir::expr *a, hb::ir::expr *b);
    void require_defaults(const expr *e);
    // lower_routine.cpp
    void collect_routines(std::span<const item> items);
    void lower_task(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    bool needs_inlining(const routine &task);
    void inline_task(const stmt &s, const routine &task, std::vector<hb::ir::stmt *> &out,
                     process_use &use);
    void call_task(const stmt &s, const routine &task, std::vector<hb::ir::stmt *> &out,
                   process_use &use);
    hb::ir::procedure *lower_procedure(const routine &task, process_use &use);
    void lower_task_body(const routine &task, const std::vector<symbol> &formals,
                         std::vector<hb::ir::stmt *> &out, process_use &use);
    void copy_result(const stmt &s, std::size_t index, const symbol &from,
                     std::vector<hb::ir::stmt *> &out, process_use &use);
    symbol temporary(std::string_view base, const decl &d);
    const hb::ir::function *lower_function(std::string_view name, location loc);
    expression_type return_type(const routine &r);
    static void drop_unused_counters(std::vector<hb::ir::signal> &locals,
                                     const std::vector<std::string_view> &counters);
    void lower_function_body(const routine &r, std::vector<hb::ir::stmt *> &body);
    void lift_signals(const routine &r, std::span<hb::ir::stmt *const> body,
                      std::vector<hb::ir::param> &params);
    hb::ir::expr *lower_call(const expr &e);
    // lower_generate.cpp
    void lower_generate_if(const item &it);
    void lower_generate_arms(const item &first);
    void lower_generate_for(const item &it);
    bool is_visible(std::string_view name) const;
    region_parts lower_block(const generate_block &block, bool stays_a_block = false);
    std::string_view block_label(const generate_block &block);
    hb::ir::region finish_region(const region_parts &parts);
    void append_region(const region_parts &made);
    void assign_targets(const std::vector<target> &targets, hb::ir::expr *value,
                        const amount &total, location loc);
    // lower_drivers.cpp
    std::set<std::string_view> check_drivers(const region_parts &parts, bool is_generated);
    void add_signal(std::string_view name, const expression_type &type, location loc);
    hb::ir::signal vector_signal(std::string_view name, const expression_type &type, location loc);
    hb::ir::expr *field_of(std::string_view whole, const amount &total, const amount &above,
                           const amount &width);

    // lower_const.cpp
    bool is_constant_expression(const expr &e);
    amount evaluate(const expr &e);
    amount evaluate_literal(const expr &e);
    amount evaluate_name(const expr &e);
    amount evaluate_operator(const expr &e);
    amount evaluate_cast(const expr &e);
    amount evaluate_concat(const expr &e);
    amount opaque(const expr &e, long long value);
    std::string expression_key(const expr &e) const;
    hb::ir::expr *integer_tree(const expr &e);
    hb::ir::expr *integer_operator(const expr &e);
    hb::ir::expr *integer_constant(long long value);
    hb::ir::expr *term_tree(const std::string &key, long long magnitude, long long &value);
    hb::ir::expr *amount_tree(const amount &a);
    amount larger(const amount &a, const amount &b, location loc);
    static amount either(const amount &a, const amount &b);
    bool is_larger(const amount &a, const amount &b, location loc);
    void require(hb::ir::binary_op op, const amount &a, const amount &b);

    // lower_expr.cpp
    hb::ir::expr *node(hb::ir::expr_kind kind, const amount &width, bool is_signed);
    hb::ir::expr *binary(hb::ir::binary_op op, hb::ir::expr *a, hb::ir::expr *b,
                         const amount &width, bool is_signed);
    hb::ir::expr *unary(hb::ir::unary_op op, hb::ir::expr *a, const amount &width);
    amount width_of(const hb::ir::expr *e) const;
    hb::ir::expr *coerce(hb::ir::expr *e, const amount &width, bool is_signed);
    hb::ir::expr *truncate(hb::ir::expr *e, const amount &width);
    expression_type self_type(const expr &e);
    expression_type binary_type(const expr &e);
    expression_type concat_type(const expr &e);
    hb::ir::expr *lower_expr(const expr &e, const amount &width, bool is_signed);
    void order_widths(const expr &e);
    hb::ir::expr *lower_own(const expr &e);
    hb::ir::expr *lower_condition(const expr &e);
    hb::ir::expr *assigned_value(const expr &e, const amount &width);
    hb::ir::expr *lower_number(const expr &e, const amount &width, bool is_signed);
    hb::ir::expr *lower_cast(const expr &e);
    hb::ir::expr *lower_fill(const expr &e, const amount &width);
    hb::ir::expr *lower_stream(const expr &e);
    // The value 'return' gives, of a function that does nothing else; else null.
    const expr *constant_body(const expr &call) const;
    void bind_arguments(const expr &call, binding &names);
    amount evaluate_select(const expr &e);
    hb::ir::expr *select_tree(const expr &e);
    void lower_return(const stmt &s, std::vector<hb::ir::stmt *> &out);
    std::string_view complemented(std::string_view bits, bool is_negation);
    std::string_view number_bits(long long value, long long width);
    hb::ir::expr *folded(hb::ir::binary_op op, const hb::ir::expr *a, const hb::ir::expr *b,
                         const amount &width);
    hb::ir::expr *literal(std::string_view bits, const amount &width);
    hb::ir::expr *lower_name(const expr &e);
    hb::ir::expr *lower_unary(const expr &e, const amount &width, bool is_signed);
    hb::ir::expr *lower_binary(const expr &e, const amount &width, bool is_signed);
    hb::ir::expr *lower_arithmetic(const expr &e, hb::ir::binary_op op, const amount &width,
                                   bool is_signed);
    hb::ir::expr *lower_comparison(const expr &e, hb::ir::binary_op op);
    hb::ir::expr *lower_shift(const expr &e, const amount &width, bool is_signed);
    hb::ir::expr *lower_concat(const expr &e);
    hb::ir::expr *lower_replicate(const expr &e);

    // lower_select.cpp
    expression_type select_type(const expr &e);
    hb::ir::expr *lower_select(const expr &e);
    hb::ir::expr *lower_word(const expr &e, symbol &memory);
    hb::ir::expr *lower_part(const expr &e, hb::ir::expr *base, const symbol &s);
    hb::ir::expr *lower_index(const expr &e, const amount &low, const amount &high);
    bool lower_target(const expr &e, target &out);

    // lower_stmt.cpp
    void lower_statement(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    void lower_assignment(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    hb::ir::stmt *assignment(const target &to, hb::ir::expr *value, location loc);
    void lower_if(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    void lower_case(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use);
    bool lower_exact_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                          process_use &use);
    bool lower_pattern_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                            process_use &use);
    void narrow_case(const stmt &s, expression_type &type);
    bool covers_all_values(const stmt &s, const expression_type &type);
    void close_case(const stmt &s, hb::ir::stmt &result, const expression_type &type);
    hb::ir::expr *case_choice_value(const expr &value, const expression_type &type);
    void lower_matching_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                             process_use &use);
    hb::ir::expr *match_condition(const stmt &s, const expr &value, const expression_type &type);
    std::span<hb::ir::stmt *> lower_body(const stmt *s, process_use &use);

    // lower_process.cpp
    void lower_always(const item &it);
    bool lower_clocked(const item &it, hb::ir::process &p, process_use &use);
    void lower_combinational(const item &it, hb::ir::process &p, process_use &use);
    void forget_temporaries(std::set<std::string_view> &names) const;
    void use_variables(hb::ir::process &p, const process_use &use);

    // lower_instance.cpp
    void lower_instance(const item &it);
    bool lower_generics(const item &it, const module_decl &child,
                        std::vector<hb::ir::connection> &out,
                        std::map<std::string_view, amount> &values);
    void declare_as_child(const std::map<std::string_view, amount> &values, const parameter *last);
    std::optional<amount> child_parameter_width(const module_decl &child,
                                                const std::map<std::string_view, amount> &values,
                                                const parameter &p);
    bool child_ports(const module_decl &child, const std::map<std::string_view, amount> &values,
                     std::map<std::string_view, port_shape> &out);
    bool fixed_child_ports(const module_decl &child,
                           const std::map<std::string_view, amount> &values,
                           std::map<std::string_view, port_shape> &out);
    bool is_whole_net(const expr &value, const port_shape &port);
    hb::ir::expr *connect_input(const expr &value, const port_shape &port,
                                std::string_view signal_name, location loc);
    hb::ir::expr *connect_output(const expr &value, const port_shape &port,
                                 std::string_view signal_name, location loc);

    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    const module_map &modules_;
    const module_decl &module_;
    const lower_options &options_;
    std::size_t errors_before_ = 0;

    std::map<std::string_view, symbol> symbols_;
    std::vector<std::string_view> declared_; // in declaration order
    std::set<std::string> taken_;            // lower-case names, for generated ones
    std::map<std::string, int> suffixes_;    // by base name: the next number to try
    std::map<std::string, atom> atoms_;
    std::set<std::string> required_;                          // elaboration checks already recorded
    std::unordered_map<const hb::ir::expr *, amount> widths_; // the symbolic ones
    std::map<std::string_view, const routine *> routines_;
    std::map<std::string_view, hb::ir::function> lowered_functions_;
    std::map<std::string_view, std::vector<std::string_view>> lifted_; // signals a function reads
    std::vector<hb::ir::function> functions_;                          // each after those it calls
    int call_depth_ = 0;
    bool is_clocked_ = false; // lowering the body of a clocked process
    bool expands_ = false;    // building an expression that may be used outside this block
    int blocks_named_ = 0;
    std::vector<hb::ir::signal> process_locals_;
    std::map<std::string_view, hb::ir::procedure *> procedures_; // of the process being lowered
    std::vector<hb::ir::procedure *> process_procedures_;        // each after those it calls

    const expression_type *result_ = nullptr; // of the function being lowered, for 'return'
    std::vector<hb::ir::generic> generics_;
    region_parts body_; // of the module
    region_parts *region_ = &body_;
    std::vector<hb::ir::expr *> checks_;
    std::map<std::string_view, hb::ir::expr *> initial_values_;
    std::map<std::string_view, std::vector<hb::ir::expr *>> memory_values_; // by position
};

// Names that mean something else for a while: a task's arguments, a loop's counter, what a
// generate block declares. Everything bound is restored on destruction.
class binding
{
  public:
    explicit binding(std::map<std::string_view, symbol> &symbols) : symbols_(symbols) {}
    binding(const binding &) = delete;
    binding &operator=(const binding &) = delete;
    binding(binding &&) = delete;
    binding &operator=(binding &&) = delete;
    ~binding()
    {
        for (auto &it : std::ranges::reverse_view(saved_)) {
            if (it.second) {
                symbols_[it.first] = *it.second;
            } else {
                symbols_.erase(it.first);
            }
        }
    }

    symbol &bind(std::string_view name, const symbol &meaning)
    {
        auto found = symbols_.find(name);
        saved_.emplace_back(name, found == symbols_.end() ? std::nullopt
                                                          : std::optional<symbol>(found->second));
        return symbols_[name] = meaning;
    }

  private:
    std::map<std::string_view, symbol> &symbols_;
    std::vector<std::pair<std::string_view, std::optional<symbol>>> saved_;
};

// Marks the signals used as numbers, which an emitter then declares as such.
void infer_numeric_types(hb::ir::module &m);

} // namespace hb::verilog
