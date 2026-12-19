// desugarer.hpp - the state shared by the desugar*.cpp files; nothing else includes it.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "verilog/desugar.hpp"

namespace hb::verilog
{

struct type_info;

struct type_field {
    std::string_view name;
    const type_info *type = nullptr;
    expr *offset = nullptr; // of its lowest bit
};

// A SystemVerilog type, reduced to what rewriting needs. Widths stay constant expressions, so
// that they may still depend on parameters.
struct type_info {
    enum class shape {
        VECTOR, // bits, maybe declared [msb:lsb]
        ARRAY,  // a packed array of 'element'
        STRUCT,
    };
    shape kind = shape::VECTOR;
    expr *width = nullptr; // all its bits
    bool is_signed = false;
    bool is_integer = false; // 'int' and its kin
    expr *msb = nullptr;     // VECTOR declared with a range
    expr *lsb = nullptr;
    const type_info *element = nullptr; // ARRAY
    expr *left = nullptr;               // ARRAY: its index range
    expr *right = nullptr;
    std::vector<type_field> fields; // STRUCT, the first in the most significant bits
};

struct entry {
    const type_info *type = nullptr;
    const expr *constant = nullptr; // a local constant's value, already rewritten
    const routine *sub = nullptr;   // a function's or task's own declaration
    bool is_type = false;           // a typedef's name
    bool is_memory = false;         // an unpacked array: 'type' is one word's
    // NOLINTNEXTLINE(readability-redundant-member-init): else aggregate init warns
    std::string_view renamed = {}; // in the output, if it can't keep its own name
};

// Where names are looked up: a module, a generate block, a function or a package.
struct scope {
    std::map<std::string_view, entry> names;
    std::vector<std::string_view> imports;                 // packages, imported whole
    std::map<std::string_view, std::string_view> imported; // 'import pkg::name': name, pkg
};

// Part of a signal: 'width' bits of 'base' from bit 'offset' up, holding a 'type'.
struct view {
    expr *base = nullptr;
    expr *offset = nullptr; // null for none
    expr *width = nullptr;
    const type_info *type = nullptr;
    bool is_rewritten = false; // a struct or packed array lies on the way
};

class desugarer
{
  public:
    desugarer(const std::vector<package_decl *> &packages, hb::common::arena &arena,
              hb::common::diagnostic_engine &diagnostics, bool flatten_ports);

    module_decl *run(const module_decl &m); // nullptr after an error

  private:
    // desugar.cpp: items, declarations and names
    void items(std::span<const item> in, std::vector<item> &out);
    void one_item(const item &it, std::vector<item> &out);
    void declaration(const item &it, std::vector<item> &out);
    decl *plain_declaration(const decl &d);
    void parameter_item(const item &it, std::vector<item> &out);
    void typedef_item(const item &it, std::vector<item> &out);
    void import_item(const item &it);
    generate_block *block(const generate_block *in);
    routine *subroutine(const routine &in);
    void add_name(std::string_view name, const entry &e, location loc);
    // Looks `name` up: in the scopes, then in imports, adding the package's item if need be.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): always 'name' then its 'pkg::'
    const entry *find(std::string_view name, std::string_view package, location loc);
    const entry *from_package(const package_decl &package, std::string_view name, location loc);
    void find_drivers(std::span<const item> in);
    void collect_names(std::span<const item> in);
    std::string_view rename_if_taken(std::string_view package, std::vector<item> &made);
    void find_drivers(const stmt *s);
    void find_whole_uses(std::span<const item> in);
    void find_whole_uses(const stmt *s);
    void find_whole_uses(const expr *e);
    void error(location loc, std::string message);
    std::string_view keep(const std::string &text);

    // desugar_types.cpp: types and constant expressions
    const type_info *type_of_ref(const type_ref &t);
    const type_info *base_type(const type_ref &t);
    const type_info *struct_type(const type_ref &t);
    const type_info *enum_type(const type_ref &t, std::vector<item> *out);
    type_info *make_type(type_info::shape kind);
    const type_info *bits_type(expr *width, bool is_signed);
    const type_info *packed_array(const type_info *element, const range &r);
    range declared_range(const type_info &t, location loc);
    static bool is_ascending(const expr *left, const expr *right);
    expr *number(long long value, location loc);
    expr *name_of(std::string_view text, location loc);
    expr *binary(std::string_view op, expr *a, expr *b);
    expr *folded(std::string_view op, expr *a, expr *b); // null if there is nothing to fold
    static std::optional<long long> constant_of(const expr *e);
    expr *sum(expr *a, expr *b); // either may be null
    static expr *node(hb::common::arena &arena, expr_kind kind, location loc);

    // desugar_expr.cpp: expressions and statements
    expr *value(const expr *e, const type_info *expected = nullptr);
    expr *target(const expr *e);
    const type_info *type_of(const expr *e);
    bool resolve(const expr &e, view &out); // false if `e` isn't a select or member chain
    bool resolve_root(const expr &e, view &out);
    expr *selected(const view &v, location loc);
    expr *position(const type_info &array, expr *index);
    expr *cast(const expr &e);
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a width, then what is cast to it
    expr *sized_cast(expr *width, expr *operand, bool is_typed, bool is_signed, location loc);
    expr *pattern(const expr &e, const type_info *expected);
    expr *struct_pattern(const expr &e, const type_info &type);
    expr *array_pattern(const expr &e, const type_info &type);
    expr *inside(const expr &e);
    expr *matches(expr *tested, const expr &choice);
    expr *bits_of(const expr &of); // what '$bits' says, or null
    expr *system_call(const expr &e);
    expr *call(const expr &e);
    std::vector<const expr *> ordered(const expr &e, const routine &sub);
    stmt *statement(const stmt *s);
    stmt *inside_case(const stmt &s);
    expr *counter_bits(const expr &e);
    expr *inlined(const expr &e);

    std::vector<std::unique_ptr<type_info>> types_; // they hold vectors, so the arena can't
    const std::vector<package_decl *> &packages_;
    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::vector<scope> scopes_;
    std::vector<item> imported_;               // package items, ahead of the module's own
    std::map<std::string_view, scope> loaded_; // by package: what of it has been added
    std::set<std::string> loading_;            // package items being added, against a cycle
    std::set<std::string_view> procedural_;
    std::set<std::string_view> own_names_;   // what the module declares, and what packages added
    const type_info *return_type_ = nullptr; // of the function being rewritten
    std::size_t errors_before_ = 0;
    std::set<std::string_view> whole_; // names of the module used on their own
    bool flatten_ports_ = false;
    bool inlines_constants_ = false;  // in a parameter's default, ahead of the constants
    std::set<const expr *> inlining_; // the constants being written out, against a cycle
};

} // namespace hb::verilog
