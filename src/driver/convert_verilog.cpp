// convert_verilog.cpp - the run for Verilog input: to VHDL or back to Verilog-2005.
// SPDX-License-Identifier: Apache-2.0
#include "driver/convert_verilog.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>

#include "emit/vhdl_emitter.hpp"
#include "ir/to_verilog.hpp"
#include "verilog/desugar.hpp"
#include "verilog/lower.hpp"
#include "verilog/parser.hpp"
#include "verilog/preprocessor.hpp"

namespace hb::driver
{

namespace
{

using comment_map = std::map<std::string, hb::common::comment_table, std::less<>>;

std::set<std::string> files_with_errors(const hb::common::diagnostic_engine &diagnostics)
{
    std::set<std::string> files;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        if (d.level == hb::common::severity::ERROR) {
            files.insert(d.loc.file);
        }
    }
    return files;
}

// A module is only written if every module it instantiates, however deep, converted too.
void drop_incomplete(hb::emit::ir_modules &modules)
{
    bool is_dropping = true;
    while (is_dropping) {
        is_dropping =
            std::erase_if(modules, [&](const auto &entry) {
                return std::any_of(
                    entry.second->instances.begin(), entry.second->instances.end(),
                    [&](const hb::ir::instance &i) { return !modules.contains(i.module_name); });
            }) != 0;
    }
}

// The top module and everything it instantiates, however deep, or in a generate.
void collect_used(std::span<const hb::verilog::item> items, const hb::verilog::module_map &modules,
                  std::set<std::string_view> &used)
{
    for (const hb::verilog::item &it : items) {
        if (it.kind == hb::verilog::item_kind::INSTANCE) {
            auto found = modules.find(it.inst->module_name);
            if (found != modules.end() && used.insert(found->first).second) {
                collect_used(found->second->items, modules, used);
            }
        }
        for (const hb::verilog::generate_block *block : {it.then_block, it.else_block}) {
            if (block) {
                collect_used(block->items, modules, used);
            }
        }
    }
}

// Options that can't apply to this conversion are refused rather than quietly ignored.
std::string refused_option(const options &opts, const resolved_settings &settings)
{
    if (settings.split_clocked) {
        return "--opt clocked-process=split isn't implemented for Verilog input yet";
    }
    if (settings.drop_init_values) {
        return "--opt init-value=drop isn't implemented for Verilog input; see --opt initial=drop";
    }
    if (!opts.arch_overrides.empty()) {
        return "--arch only applies to VHDL input";
    }
    static const std::set<std::string_view> standards = {"", "93", "93c", "08", "2008"};
    if (opts.to == target_language::VHDL && !standards.contains(opts.std_name)) {
        return std::format("--std {}: VHDL output is 93 or 2008", opts.std_name);
    }
    return {};
}

bool read_inputs(const options &opts, const resolved_settings &settings, hb::common::arena &arena,
                 hb::common::diagnostic_engine &diagnostics, comment_map &comments,
                 std::vector<hb::verilog::token> &tokens)
{
    hb::verilog::preprocessor preprocessor(arena, diagnostics, opts.search_dirs);
    for (const key_value &define : opts.defines) {
        preprocessor.define(define.key, define.value);
    }
    bool all_loaded = true;
    for (const std::string &input : opts.inputs) {
        hb::common::comment_table *table = settings.strip_comments ? nullptr : &comments[input];
        if (!preprocessor.add_file(input, table, tokens)) {
            diagnostics.report(hb::common::severity::ERROR, {input, 0, 0}, "cannot open file");
            all_loaded = false;
        }
    }
    tokens.emplace_back();
    return all_loaded;
}

// The SystemVerilog modules as plain Verilog. A package that didn't parse may lack something
// any of them uses, so then none of them is converted.
std::vector<hb::verilog::module_decl *>
rewrite_systemverilog(const std::vector<hb::verilog::module_decl *> &parsed,
                      const std::vector<hb::verilog::package_decl *> &packages,
                      const std::set<std::string> &broken, hb::common::arena &arena,
                      hb::common::diagnostic_engine &diagnostics, bool flatten_ports)
{
    bool packages_parsed = std::ranges::none_of(
        packages, [&](const auto *p) { return broken.contains(std::string(p->loc.file)); });
    std::vector<hb::verilog::module_decl *> out;
    for (hb::verilog::module_decl *m : parsed) {
        if (!m->is_sv) {
            out.push_back(m);
        } else if (packages_parsed && !broken.contains(std::string(m->loc.file))) {
            std::vector<hb::verilog::module_decl *> one =
                hb::verilog::desugar({m}, packages, arena, diagnostics, flatten_ports);
            out.insert(out.end(), one.begin(), one.end());
        }
    }
    return out;
}

// False, after saying so, if there is no module `top`; else `used` is it and what it builds on.
bool select_top(const std::string &top, const hb::verilog::module_map &modules,
                std::set<std::string_view> &used, hb::common::diagnostic_engine &diagnostics)
{
    auto found = modules.find(top);
    if (found == modules.end()) {
        diagnostics.report(hb::common::severity::ERROR, {"hdlbridge", 0, 0},
                           std::format("--top-module {}: no such module", top));
        return false;
    }
    used.insert(found->first);
    collect_used(found->second->items, modules, used);
    return true;
}

// The module '-G' applies to: --top-module, else the only one no other instantiates.
const hb::verilog::module_decl *generic_top(const std::string &top,
                                            const hb::verilog::module_map &modules)
{
    if (!top.empty()) {
        return modules.at(top);
    }
    std::set<std::string_view> used;
    for (const auto &[name, m] : modules) {
        collect_used(m->items, modules, used);
    }
    const hb::verilog::module_decl *root = nullptr;
    for (const auto &[name, m] : modules) {
        if (!used.contains(name)) {
            if (root) {
                return nullptr;
            }
            root = m;
        }
    }
    return root;
}

// '-G name=value' gives a parameter of the top module a new default; it stays a generic.
bool apply_generics(const options &opts, const hb::verilog::module_map &modules,
                    hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics)
{
    auto refuse = [&](std::string message) {
        diagnostics.report(hb::common::severity::ERROR, {"hdlbridge", 0, 0}, std::move(message));
        return false;
    };
    if (opts.generics.empty()) {
        return true;
    }
    const hb::verilog::module_decl *top = generic_top(opts.top_module, modules);
    if (!top) {
        return refuse("-G needs --top-module: there isn't one module that no other instantiates");
    }
    for (const key_value &generic : opts.generics) {
        std::vector<hb::verilog::token> tokens;
        hb::verilog::preprocessor preprocessor(arena, diagnostics, {});
        preprocessor.add_text("-G", generic.value, nullptr, tokens);
        tokens.emplace_back();
        std::size_t errors_before = diagnostics.error_count();
        hb::verilog::expr *value = hb::verilog::parser(tokens, arena, diagnostics).parse_value();
        if (diagnostics.error_count() != errors_before) {
            return refuse(std::format("-G {}: '{}' isn't a value", generic.key, generic.value));
        }
        if (!hb::verilog::override_parameter(*top, generic.key, value)) {
            return refuse(
                std::format("-G {}: module '{}' has no such parameter", generic.key, top->name));
        }
    }
    return true;
}

// One file per converted module, in the order the sources declare them.
void emit_modules(const std::vector<hb::verilog::module_decl *> &parsed,
                  const hb::emit::ir_modules &lowered, const hb::emit::style_options &style,
                  comment_map *comments, const std::filesystem::path &output_dir,
                  hb::common::diagnostic_engine &diagnostics,
                  std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                  std::vector<hb::emit::name_mapping> &name_map)
{
    for (const hb::verilog::module_decl *m : parsed) {
        auto found = lowered.find(m->name);
        if (found == lowered.end()) {
            continue;
        }
        std::string file(m->loc.file);
        if (m->name.find_first_of("/\\") != std::string_view::npos) {
            diagnostics.report(hb::common::severity::ERROR, {file, m->loc.line, m->loc.column},
                               std::format("module '{}' can't be used as a file name", m->name));
            continue;
        }
        std::size_t errors_before = diagnostics.error_count();
        std::size_t names_before = name_map.size();
        std::string text = hb::emit::emit_vhdl(*found->second, file, lowered, &name_map, style,
                                               comments ? &(*comments)[file] : nullptr);
        for (std::size_t i = names_before; i < name_map.size(); ++i) {
            diagnostics.report(
                hb::common::severity::WARNING, {file, 0, 0},
                std::format("'{}' is renamed to '{}' in the generated VHDL (see --name-map)",
                            name_map[i].original, name_map[i].renamed),
                "RENAME");
        }
        if (diagnostics.error_count() == errors_before) {
            outputs.emplace_back(output_dir / (std::string(m->name) + ".vhd"), std::move(text));
        }
    }
}

hb::ir::verilog_options verilog_output_options(const resolved_settings &settings)
{
    hb::ir::array_ports arrays = hb::ir::array_ports::ERROR;
    if (settings.split_array_ports) {
        arrays = hb::ir::array_ports::SPLIT;
    } else if (settings.flatten_array_ports) {
        arrays = hb::ir::array_ports::FLATTEN;
    }
    return {arrays, settings.flatten_records};
}

// Like emit_modules, for Verilog-2005: each module is first rewritten into what that can say.
void emit_verilog_modules(const std::vector<hb::verilog::module_decl *> &parsed,
                          const hb::emit::ir_modules &lowered, const resolved_settings &settings,
                          const hb::emit::style_options &style, comment_map *comments,
                          const std::filesystem::path &output_dir, hb::common::arena &arena,
                          hb::common::diagnostic_engine &diagnostics,
                          std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                          std::vector<hb::emit::name_mapping> &name_map)
{
    for (const hb::verilog::module_decl *m : parsed) {
        auto found = lowered.find(m->name);
        if (found == lowered.end()) {
            continue;
        }
        std::string file(m->loc.file);
        hb::common::source_location at{file, m->loc.line, m->loc.column};
        if (m->name.find_first_of("/\\") != std::string_view::npos) {
            diagnostics.report(hb::common::severity::ERROR, at,
                               std::format("module '{}' can't be used as a file name", m->name));
            continue;
        }
        std::size_t errors_before = diagnostics.error_count();
        std::size_t names_before = name_map.size();
        std::vector<hb::ir::lowering_warning> notes;
        hb::ir::module rewritten = *found->second; // the rewrite edits what it is given
        std::vector<std::string> problems = hb::ir::lower_for_verilog(
            rewritten, {}, arena, notes, verilog_output_options(settings));
        std::string text;
        if (problems.empty()) {
            hb::emit::verilog_result result = hb::emit::emit_verilog(
                rewritten, file, &name_map, style, comments ? &(*comments)[file] : nullptr);
            text = std::move(result.text);
            problems = std::move(result.errors);
        }
        for (const std::string &problem : problems) {
            diagnostics.report(
                hb::common::severity::ERROR, at,
                std::format("module '{}' can't be written as Verilog: {}", m->name, problem));
        }
        for (std::size_t i = names_before; i < name_map.size(); ++i) {
            diagnostics.report(
                hb::common::severity::WARNING, at,
                std::format("'{}' is renamed to '{}' in the generated Verilog (see --name-map)",
                            name_map[i].original, name_map[i].renamed),
                "RENAME");
        }
        if (diagnostics.error_count() == errors_before) {
            outputs.emplace_back(output_dir / (std::string(m->name) + ".v"), std::move(text));
        }
    }
}

} // namespace

bool convert_verilog(const options &opts, const resolved_settings &settings,
                     const std::filesystem::path &output_dir, hb::common::arena &arena,
                     hb::common::diagnostic_engine &diagnostics,
                     std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                     std::vector<hb::emit::name_mapping> &name_map)
{
    if (std::string refused = refused_option(opts, settings); !refused.empty()) {
        diagnostics.report(hb::common::severity::ERROR, {"hdlbridge", 0, 0}, refused);
        return true;
    }
    hb::verilog::lower_options lower_options = settings.verilog;
    bool is_vhdl93 = opts.std_name.starts_with("93");
    bool to_verilog = opts.to == target_language::VERILOG;
    lower_options.matching_case =
        lower_options.matching_case && !is_vhdl93 && !to_verilog; // VHDL-2008's 'case?'
    lower_options.is_vhdl93 = is_vhdl93 && !to_verilog;
    lower_options.to_verilog = to_verilog;
    comment_map comments;
    std::vector<hb::verilog::token> tokens;
    bool all_loaded = read_inputs(opts, settings, arena, diagnostics, comments, tokens);
    hb::verilog::parser parser(tokens, arena, diagnostics);
    std::vector<hb::verilog::module_decl *> parsed = parser.parse_source();
    // A parse error may have dropped something from any module of its file.
    std::set<std::string> broken = files_with_errors(diagnostics);
    parsed = rewrite_systemverilog(parsed, parser.packages(), broken, arena, diagnostics,
                                   settings.flatten_array_ports);
    hb::verilog::module_map modules;
    for (const hb::verilog::module_decl *m : parsed) {
        if (!modules.emplace(m->name, m).second) {
            diagnostics.report(hb::common::severity::ERROR,
                               {std::string(m->loc.file), m->loc.line, m->loc.column},
                               std::format("module '{}' is declared more than once", m->name));
        }
    }
    std::set<std::string_view> used;
    if (!opts.top_module.empty() && !select_top(opts.top_module, modules, used, diagnostics)) {
        return all_loaded;
    }
    if (!apply_generics(opts, modules, arena, diagnostics)) {
        return all_loaded;
    }
    hb::emit::ir_modules lowered;
    for (const hb::verilog::module_decl *m : parsed) {
        bool is_wanted = opts.top_module.empty() || used.contains(m->name);
        if (!is_wanted || broken.contains(std::string(m->loc.file))) {
            continue;
        }
        if (hb::ir::module *ir =
                hb::verilog::lower(arena, diagnostics, modules, *m, lower_options)) {
            lowered.emplace(ir->name, ir);
        }
    }
    drop_incomplete(lowered);
    hb::emit::style_options style;
    style.indent_width = settings.indent_width;
    style.indent_char = settings.indent_char;
    style.crlf = settings.crlf;
    style.upper_keywords = settings.upper_keywords;
    style.vhdl93 = is_vhdl93;
    comment_map *kept = settings.strip_comments ? nullptr : &comments;
    if (to_verilog) {
        emit_verilog_modules(parsed, lowered, settings, style, kept, output_dir, arena, diagnostics,
                             outputs, name_map);
    } else {
        emit_modules(parsed, lowered, style, kept, output_dir, diagnostics, outputs, name_map);
    }
    return all_loaded;
}

} // namespace hb::driver
