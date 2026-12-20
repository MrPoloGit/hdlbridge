// verilog_lowerer.hpp - the state shared by the files that implement lower_for_verilog.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/arena.hpp"
#include "ir/ir.hpp"
#include "ir/to_verilog.hpp"

namespace hb::ir
{

// A bit position: a constant plus, when a generic or a variable decides, an expression.
struct position {
    long long constant = 0;
    expr *symbolic = nullptr;
};

// What a name stands for while lowering: its declared type, and whether an array of it is packed
// into one vector (a localparam array, or an array that is a record's field).
struct bound_name {
    type kind;
    bool packed = false;
};

// One piece of a split port: its port name, the field name or array index it is, its type, and
// the bits of the port's packed vector it covers.
struct port_leaf {
    std::string name;
    std::string_view field;
    int index = 0;
    type kind;
    long long low = 0;
    long long width = 0;
};

// The bits of `inner` that a record field or a packed array element covers.
struct window {
    expr *inner = nullptr;
    position low;
    position width;
};

// How wide a cast result is: a number, 'int', a width written as text, or an expression.
struct cast_width {
    int number = 0;
    bool is_int = false;
    std::string_view text;
    expr *symbolic = nullptr;
};

struct jump_state;

// A whole-memory assignment as a loop over its words: the loop's bounds, its variable, and what
// each word gets.
struct memory_words {
    std::string_view memory;
    std::string_view variable;
    expr *first = nullptr;
    expr *last = nullptr;
    expr *value = nullptr;
};

class verilog_lowerer
{
  public:
    verilog_lowerer(module &m, hb::common::arena &arena, const verilog_options &options)
        : m_(m), arena_(arena), options_(options)
    {
    }

    std::vector<std::string> run(std::span<const type_package *const> packages);
    const std::vector<lowering_warning> &warnings() const { return warnings_; }

  private:
    // to_verilog.cpp: the module, its regions and statements
    void collect_types(std::span<const type_package *const> packages);
    void lower_region(region &r, bool is_module);
    void lower_process(process &p);
    void lower_function(function &f);
    void lower_stmts(std::span<stmt *> body, const type *result);
    void lower_stmt(stmt &s, const type *result);
    void lower_instance(instance &inst, std::vector<signal> &wires,
                        std::vector<concurrent_assign> &drivers);
    bool is_whole_memory(std::string_view target, const expr *index, std::string_view field,
                         const expr *target_expr) const;
    std::optional<memory_words> memory_words_of(std::string_view name, expr *value);
    generate *memory_generate(const concurrent_assign &a);
    void memory_loop(stmt &s);
    void drop_unused_functions();
    // verilog_ports.cpp: the interface
    std::vector<port_leaf> port_leaves(const type &kind, const std::string &prefix);
    bool name_taken(std::string_view name) const;
    std::optional<port> leaf_port(const port &p, const port_leaf &leaf);
    void lower_ports();
    bool splits_port(const type &kind) const;
    expr *window_of_leaf(const std::vector<port_leaf> &leaves, const expr *whole, position low,
                         position width);
    void pack_array_actual(connection &c, instance &inst, std::vector<signal> &wires,
                           std::vector<concurrent_assign> &drivers);
    void expand_port_connection(const connection &c, std::vector<connection> &out);
    static expr *field_of_construct(const expr &record, std::string_view field);
    // verilog_strings.cpp: the string pieces of messages
    void string_calls(const expr *e, std::vector<std::string_view> &names) const;
    expr *selected_text(const expr &e, int depth);
    expr *returned_text(std::span<stmt *const> body, const function &f, std::span<expr *const> args,
                        int depth);
    expr *with_arguments(const expr &e, const function &f, std::span<expr *const> args);
    void strip_string_message(stmt &s);
    void strip_string_messages(std::span<stmt *> body);
    void strip_string_messages(region &r);
    void split_mixed_drivers(region &r, const std::unordered_set<std::string> &procedural);
    void add_enum_literals();
    void add_helpers();
    type flat(type t, std::string_view what);

    // verilog_expr.cpp: expressions
    expr *rewrite(expr *e, const type *expected);
    expr *copy_with_children(const expr &e);
    std::optional<type> type_of(const expr *e);
    bool is_packed(const expr *e);
    expr *lower_field(expr &e);
    expr *lower_index(expr &e);
    expr *lower_slice(expr &e);
    expr *pattern_value(expr &e, const type &kind, std::size_t i, const std::string &key);
    expr *pattern_replicate(expr &e, const type &expected);
    expr *rewrite_aggregate(expr &e, const type *expected);
    expr *unsigned_of(expr *value);
    void match_signedness(expr &node);
    bool keeps_sign(const expr *e) const;
    void isolate_sign(expr *&a, expr *&b);
    expr *rewrite_binary(expr &e, const type *expected);
    expr *rewrite_call(expr &e);
    expr *spell_out_extension(expr *e, long long to);
    expr *pad_symbolic(expr *operand, int target, bool want_signed);
    expr *lower_pattern(expr &e, const type &expected);
    expr *lower_record_construct(expr &e, const type *expected);
    expr *sized(expr *value, const type &t);
    expr *fill_of(expr &e, const type *expected);
    expr *wrap_signed(expr *value, const type &t);
    std::optional<long long> known_width(const expr *e);
    std::optional<long long> name_width(const expr *e);
    std::optional<long long> index_width(const expr *e);
    std::optional<long long> call_width(const expr *e);
    static bool is_self_determined(const expr *e);
    bool has_no_size(const expr *e) const;
    std::optional<position> symbolic_width(expr *e);
    bool is_signed_value(const expr *e);
    template <typename T> std::optional<type> lower_target(T &item);

    // verilog_records.cpp: layouts and positions
    const record_type *find_record(std::string_view name) const;
    std::optional<position> type_width(const type &t, bool whole);
    bool field_layout(const record_type &r, std::string_view field, position &offset,
                      const type *&kind);
    expr *make_window(expr *inner, position low, position width);
    window as_window(expr *e) const;
    std::optional<position> array_offset(const type &array, expr *index);
    expr *position_expr(const position &p);
    static position from_expr(expr *e);
    position plus(const position &a, const position &b);
    position scaled(const position &a, long long factor);
    position times(const position &a, const position &b);
    type pack_array(type t);

    // verilog_casts.cpp: size casts as functions
    // A cast's result is signed as its operand is, unless `result_signed` says.
    expr *make_cast(const cast_width &width, expr *operand,
                    std::optional<bool> result_signed = std::nullopt);
    expr *resize_directly(expr *operand, int target, bool want_signed);
    expr *lower_resize(expr &e);
    expr *lower_size_cast(expr &e);
    // `source`: the operand is wider than the cast and narrowed inside; `widen`: it is narrower,
    // and is taken at its own width and extended inside (by sign when `widen_signed`).
    std::string_view cast_function(const cast_width &width, bool is_signed, int source, int widen,
                                   bool widen_signed);
    int helper_home(const cast_width &width) const;
    const function *find_helper(std::string_view name) const;
    expr *signed_of(expr *value);
    expr *top_bit(const expr *operand, long long width);

    // verilog_jumps.cpp: early exits as flags
    std::span<stmt *> remove_jumps(std::span<stmt *> body, std::string_view result_name,
                                   std::vector<signal> &locals);
    std::vector<stmt *> lower_list(std::span<stmt *> in, jump_state &st, unsigned &mask);
    std::vector<stmt *> lower_loop(stmt &s, jump_state &st, unsigned &mask);
    stmt *lower_branches(stmt &s, jump_state &st, unsigned &mask);
    std::string_view jump_flag(jump_state &st, std::string_view &slot, std::string_view prefix);
    stmt *flag_assign(std::string_view flag, bool value);
    stmt *flag_guard(const std::vector<std::string_view> &flags, const std::vector<stmt *> &body);
    static std::vector<std::string_view> flags_of(const jump_state &st, unsigned mask);
    std::span<stmt *> prune_flags(std::span<stmt *> list,
                                  const std::unordered_set<std::string_view> &dead);

    // small helpers
    void fail(const std::string &why);
    // What a name is looked up by: VHDL ignores case, Verilog does not.
    std::string key(std::string_view name) const;
    std::string_view store(const std::string &text);
    expr *make(expr_kind kind);
    expr *int_const(long long value);
    expr *name_ref(std::string_view text);
    expr *binary(binary_op op, const expr *a, const expr *b);
    stmt *make_stmt(stmt_kind kind);
    stmt *assign_stmt(std::string_view target, expr *value);
    void push_scope() { scopes_.emplace_back(); }
    void pop_scope() { scopes_.pop_back(); }
    void declare(std::string_view name, const type &kind, bool packed = false);
    std::unordered_set<std::string> genvars_;
    const bound_name *lookup(std::string_view name) const;

    struct enum_literal {
        std::string_view name;
        int value = 0;
        type kind;
    };

    module &m_;
    hb::common::arena &arena_;
    verilog_options options_;
    std::vector<std::string> errors_;
    std::vector<lowering_warning> warnings_;
    std::unordered_set<std::string> string_functions_; // lowercase names of those returning string
    std::unordered_map<std::string, const record_type *> records_;
    std::unordered_map<std::string, std::size_t> literal_index_;
    std::vector<enum_literal> literals_;
    std::unordered_set<std::string> literals_used_;
    std::vector<std::unordered_map<std::string, bound_name>> scopes_;
    std::unordered_map<std::string, const function *> functions_;
    std::unordered_map<const expr *, window> windows_;
    // The pieces of each split 'inout' port, by lowercase name. Such a port has no packed signal
    // to select from, so a field or element is the piece's own port.
    std::unordered_map<std::string, std::vector<port_leaf>> split_inout_;
    std::unordered_set<std::string_view> signed_helpers_;
    std::vector<function> helpers_;
    std::vector<std::size_t> arm_starts_;            // scope depth where each open arm begins
    std::vector<std::vector<function>> arm_helpers_; // helpers for the constants of each open arm
    std::vector<int> arm_ids_;
    int helper_count_ = 0;
    int arm_count_ = 0;
    std::unordered_map<std::string, std::string_view> cast_names_;
    std::unordered_set<const stmt *> done_;
    std::unordered_set<std::string> procedural_; // names a process assigns
    std::unordered_set<std::string> padded_;     // functions given an argument they ignore
    bool lvalue_ = false;
    int place_depth_ = 0;
    int flag_count_ = 0;
};

} // namespace hb::ir
