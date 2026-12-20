// sv_internal.hpp - what the files of the SystemVerilog and Verilog emitter share.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/case.hpp"
#include "common/comments.hpp"
#include "emit/sv_emitter.hpp"
#include "ir/ir.hpp"
#include "ir/walk.hpp"

namespace hb::emit
{

bool is_reserved_word(std::string_view name);
// `mark` says which language a neutralised tool comment came from.
std::string comment_text(std::string_view text, std::string_view mark);

// What a declaration is for: it decides between 'logic', 'reg' and 'wire', or no word at all.
enum class net_role : std::uint8_t {
    SIGNAL,
    PARAM,
    LOCAL,
};

// Per-module emitter state: tracks every identifier this module has had
// to rename so far (so a name is escaped the same way everywhere it is
// used, and only once), and where to record it for `--name-map`.
struct emitter {
    std::unordered_map<std::string_view, std::string> renamed;
    std::unordered_map<std::string, std::string_view> declared; // lowercase -> as declared
    std::vector<name_mapping> *name_map = nullptr;
    style_options style;
    int width_checks = 0; // numbers their generate blocks
    const hb::common::comment_table *comments = nullptr;
    std::unordered_set<int> led, trailed; // source lines whose comments are already out
    bool verilog = false;                 // Verilog-2005 rather than SystemVerilog
    // The IR came through the Verilog rewrite: fills are spelled out, 'integer' stays 4-state.
    bool rewritten = false;
    std::unordered_set<std::string> nets; // signals on an instance's inout: SV needs a net there
    std::unordered_set<std::string> regs; // lowercase names a process assigns, so 'reg' not 'wire'
    std::unordered_set<std::string_view> genvars; // already declared
    std::vector<std::string> errors;              // what Verilog cannot say
    int process_blocks = 0;                       // numbers the blocks that hold declarations
    int generate_depth = 0;
    bool is_once_declared = false;             // 'hb_once', by a block around the one being written
    std::vector<std::string> active_genvars;   // lowercase: those of the generate loops around
    std::deque<std::string> kept;              // spellings given to loop variables
    std::unordered_set<std::string> constants; // lowercase generics and localparams

    bool is_case_sensitive = false; // the source's names differ by case alone

    // What a name is looked up by.
    std::string key(std::string_view name) const
    {
        return is_case_sensitive ? std::string(name) : hb::common::to_lower(name);
    }

    std::string_view source_mark() const { return is_case_sensitive ? "source" : "vhdl"; }

    void fail(const std::string &why)
    {
        if (std::find(errors.begin(), errors.end(), why) == errors.end()) {
            errors.push_back(why);
        }
    }

    // The word that opens a declaration: SV's 'logic', or Verilog's 'reg' for what a process
    // assigns, 'wire' for the rest of a signal, '' for a parameter or argument.
    std::string_view net_word(std::string_view name, net_role role) const
    {
        if (!verilog) {
            return role == net_role::SIGNAL && nets.contains(key(name)) ? "wire logic" : "logic";
        }
        if (role != net_role::SIGNAL) {
            return role == net_role::LOCAL ? "reg" : "";
        }
        return regs.contains(key(name)) ? "reg" : "wire";
    }

    // Returns `name`, escaped (IEEE 1800 escaped identifier syntax,
    // `\name ` with the trailing space the delimiter) if it collides
    // with a SystemVerilog keyword, otherwise unchanged.
    std::string resolve(std::string_view name)
    {
        auto it = renamed.find(name);
        if (it != renamed.end()) {
            return it->second;
        }
        if (!is_reserved_word(name)) {
            return std::string(name);
        }
        std::string escaped = std::format("\\{} ", name);
        renamed.emplace(name, escaped);
        if (name_map) {
            name_map->push_back({std::string(name), escaped});
        }
        return escaped;
    }

    void declare(std::string_view name) { declared[key(name)] = name; }

    // A loop variable's spelling: a Verilog genvar owns its name inside its generate block, so a
    // 'for' variable of the same name there is renamed.
    std::string loop_name(std::string_view name)
    {
        std::string key = this->key(name);
        if (!verilog ||
            std::find(active_genvars.begin(), active_genvars.end(), key) == active_genvars.end()) {
            return std::string(name);
        }
        std::string spelled = std::string(name) + "_loop";
        if (name_map) {
            name_map->push_back({std::string(name), spelled});
        }
        return spelled;
    }

    void declare_loop(std::string_view name)
    {
        std::string spelled = loop_name(name);
        declared[key(name)] = spelled == name ? name : std::string_view(kept.emplace_back(spelled));
    }

    // A reference to a signal-like object, spelled as declared: SV is case-sensitive, VHDL isn't.
    std::string ref(std::string_view name)
    {
        auto it = declared.find(key(name));
        return resolve(it != declared.end() ? it->second : name);
    }

    // One indent level of text ('--style indent'/'indent-char', docs/PLAN.md section 5). Level 1 is
    // the emitter's own module-body indent, used regardless of that option.
    std::string indent(int level) const
    {
        // A braced list would pick std::string's initializer_list<char> constructor, not the fill
        // constructor needed here, narrowing the count to a char.
        // NOLINTNEXTLINE(modernize-return-braced-init-list)
        return std::string(static_cast<std::size_t>(level) *
                               static_cast<std::size_t>(style.indent_width),
                           style.indent_char);
    }

    // The comment lines between 'line' and the code before it, each only ever once.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    std::string lead(int line, int level)
    {
        std::string out;
        if (!comments || line <= 0) {
            return out;
        }
        auto code = comments->code.lower_bound(line);
        int after = code == comments->code.begin() ? 0 : *std::prev(code);
        for (auto it = comments->own.upper_bound(after);
             it != comments->own.end() && it->first < line; ++it) {
            if (led.insert(it->first).second) {
                out += indent(level) + comment_text(it->second, source_mark()) + "\n";
            }
        }
        return out;
    }

    // The comment after the code on 'line', ready to end an output line.
    std::string trail(int line)
    {
        if (!comments || !comments->trailing.contains(line) || !trailed.insert(line).second) {
            return "";
        }
        return "  " + comment_text(comments->trailing.at(line), source_mark());
    }
};

// Written in sv_expr.cpp
void attach(std::string &out, std::size_t start, const std::string &lead, const std::string &trail);
std::string emit_expr(emitter &ctx, const hb::ir::expr &e);
std::string emit_condition(emitter &ctx, const hb::ir::expr &e);
std::string emit_decl(emitter &ctx, const hb::ir::type &t, std::string_view name,
                      net_role role = net_role::SIGNAL);
std::string emit_generic_header(emitter &ctx, std::span<const hb::ir::generic> generics);
std::string emit_enum_typedef(emitter &ctx, const hb::ir::enum_type &e);
std::string emit_record_typedef(emitter &ctx, const hb::ir::record_type &r);
std::string emit_port(emitter &ctx, const hb::ir::port &p);
void append_item(std::string &list, const std::string &item);
std::string escape_string(std::string_view s);
std::string string_pre_size_initializer(const hb::ir::type &t);
std::string type_suffix(emitter &ctx, const hb::ir::type &t);

// Written in sv_stmt.cpp
void emit_stmts(emitter &ctx, std::string &out, std::span<hb::ir::stmt *> stmts, bool sequential,
                int level);
std::string emit_region(emitter &ctx, const hb::ir::region &r);
std::string emit_function(emitter &ctx, const hb::ir::function &f);
std::string emit_elaboration_check(emitter &ctx, const std::string &condition,
                                   const std::string &label, std::string_view message);

} // namespace hb::emit
