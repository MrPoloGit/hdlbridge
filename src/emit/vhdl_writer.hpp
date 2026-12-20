// vhdl_writer.hpp - the state shared by the vhdl_*.cpp files; nothing else includes it.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "emit/vhdl_emitter.hpp"
#include "emit/vhdl_names.hpp"

namespace hb::emit
{

// How a value is typed in VHDL.
enum class rep {
    BIT, // std_logic
    VEC, // std_logic_vector
    UNS,
    SGN,
};

struct signal_info {
    rep kind = rep::BIT; // of the signal, or of one word of a memory
    int width = 1;
    int low = 0;
    bool is_memory = false;
    bool is_integer = false; // a generic or constant of type integer
    bool is_variable = false;
};

// An expression's text, and whether it can be an operand without parentheses.
struct rendered {
    std::string text;
    rep kind = rep::BIT;
    bool is_atomic = true;

    std::string operand() const { return is_atomic ? text : "(" + text + ")"; }
};

// One bit for every parameter value: a parameter-sized vector stays a vector.
inline bool is_bit(const hb::ir::expr &e) { return e.width == 1 && !e.width_expr; }

rep rep_of(const hb::ir::type &type);
std::string_view type_name(rep kind);

class vhdl_writer
{
  public:
    vhdl_writer(const hb::ir::module &module, const ir_modules &modules,
                std::vector<name_mapping> *name_map, const style_options &style,
                const hb::common::comment_table *comments);

    std::string write(std::string_view source_file);

  private:
    // vhdl_expr.cpp
    std::string value(const hb::ir::expr &e, rep want);
    std::string condition(const hb::ir::expr &e);
    std::string integer(const hb::ir::expr &e);
    std::string integer_test(const hb::ir::expr &e);
    std::string width_text(const hb::ir::expr &e);
    rendered natural(const hb::ir::expr &e, rep want);
    rendered convert(rendered from, rep want, const hb::ir::expr &e);
    std::string integer_bits(const hb::ir::expr &from, const std::string &value,
                             const hb::ir::expr &sized);
    rendered name_value(const hb::ir::expr &e, rep want);
    rendered literal(const hb::ir::expr &e, rep want);
    rendered unary_value(const hb::ir::expr &e, rep want);
    static rendered typed(rendered operand, const hb::ir::expr &e);
    rendered binary_value(const hb::ir::expr &e, rep want);
    rendered bit_operation(const hb::ir::expr &e, rep want);
    rendered arithmetic(const hb::ir::expr &e);
    rendered comparison(const hb::ir::expr &e, bool is_boolean);
    std::string operand_beside(const hb::ir::expr &side, rep kind, const hb::ir::expr &other,
                               bool is_other_number);
    rendered shift(const hb::ir::expr &e);
    rendered concatenation(const hb::ir::expr &e, rep want);
    rendered replication(const hb::ir::expr &e, rep want);
    rendered resized(const hb::ir::expr &e);
    rendered selected(const hb::ir::expr &e);
    static std::string small_number(const hb::ir::expr &e, bool is_signed);
    rep natural_rep(const hb::ir::expr &e) const;
    std::string select_suffix(const hb::ir::expr &e);
    bool is_flag(const hb::ir::expr &e) const;
    static bool is_moving_slice(const hb::ir::expr &e);
    std::string use_helper(std::string_view helper);

    // vhdl_emitter.cpp
    void declare_interface();
    std::string entity_text();
    std::string declarations();
    std::string helpers() const;
    std::string helper_package(const std::set<std::string> &used, std::string_view name) const;
    std::string vector_type_text(const hb::ir::type &type, rep kind);
    std::string signal_type_text(const hb::ir::type &type);
    std::string instance_text(const hb::ir::instance &i, int level);
    std::string lead(int line, int level);
    bool is_blank_in_source(int line) const;
    std::string ports_text();
    std::string signal_declarations(std::span<const hb::ir::signal> signals, int level);
    std::string constant_declarations(std::span<const hb::ir::localparam> constants, int level);
    std::string initial_words(const hb::ir::signal &s);

    // vhdl_region.cpp
    void declare_constants(const hb::ir::region &r);
    void declare_signals(const hb::ir::region &r);
    std::string region_text(const hb::ir::region &r, int level);
    std::string generate_text(const hb::ir::generate &g, int level);
    std::string function_text(const hb::ir::function &f);
    const hb::ir::function *function_named(std::string_view name) const;
    std::string call_text(const hb::ir::expr &e);
    std::string trail(int line);
    std::string indent(int level) const;

    // vhdl_93.cpp
    std::string sensitivity_list(const hb::ir::process &p);
    std::vector<const hb::ir::port *> stood_in_outputs() const;
    std::string redirect_outputs(std::span<const hb::ir::port *const> ports, std::string &declared);
    std::string qualified_selector(const hb::ir::expr &selector, rep kind);
    std::string conditional_assignment(const std::string &head, const hb::ir::expr &v, rep kind,
                                       int level);
    std::string separate_generates(const hb::ir::generate &g, int level);

    // vhdl_stmt.cpp
    std::string process_text(const hb::ir::process &p, int level);
    std::string procedure_text(const hb::ir::procedure &made, int level);
    std::string call_statement(const hb::ir::stmt &s, int level);
    std::string variable_text(const hb::ir::signal &local, int level);
    void declare_variable(std::string_view name, const hb::ir::type &type);
    std::string loop_text(const hb::ir::stmt &s, int level);
    std::string statements(std::span<hb::ir::stmt *const> body, int level);
    std::string statement(const hb::ir::stmt &s, int level);
    std::string if_text(const hb::ir::stmt &s, int level);
    std::string case_text(const hb::ir::stmt &s, int level);
    std::string concurrent_text(const hb::ir::concurrent_assign &a, int level);
    std::string target_text(std::string_view name, const hb::ir::expr *select, rep &kind);
    std::string assigned_text(const hb::ir::expr &value, rep want);

    const hb::ir::module &module_;
    const ir_modules &modules_;
    const style_options &style_;
    const hb::common::comment_table *comments_;
    vhdl_names names_;
    std::map<std::string_view, signal_info> signals_;
    std::set<std::string> helpers_;
    std::set<int> used_comments_;
    std::set<int> trailed_;   // lines whose trailing comment is out
    std::set<int> blanked_;   // lines a source's blank line has been put above
    rep returned_ = rep::VEC; // what the function being written returns
    bool is_static_ = false;  // writing a generic or a constant
};

} // namespace hb::emit
