// convert_verilog.cpp - the run for Verilog input: to VHDL, SystemVerilog or Verilog-2005.
// SPDX-License-Identifier: Apache-2.0
#include "driver/convert_verilog.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>

#include "emit/vhdl_emitter.hpp"
#include "ir/to_verilog.hpp"
#include "ir/upgrade.hpp"
#include "verilog/desugar.hpp"
#include "verilog/lower.hpp"
#include "verilog/parser.hpp"
#include "verilog/preprocessor.hpp"

namespace hb::driver
{

namespace
{

using comment_map = std::map<std::string, hb::common::comment_table, std::less<>>;

struct vhdl_unit {
    const hb::verilog::module_decl *module = nullptr;
    std::string file;
    std::string text;
};

// Where module `m` first spells `name`, which is where it declares it. The module's own position
// for a name the source doesn't spell.
hb::common::source_location first_spelled(std::span<const hb::verilog::token> tokens,
                                          const hb::verilog::module_decl &m, std::string_view name)
{
    bool is_inside = false;
    for (const hb::verilog::token &t : tokens) {
        is_inside =
            is_inside || (t.line == m.loc.line && t.column == m.loc.column && t.file == m.loc.file);
        if (!is_inside || t.kind != hb::verilog::token_kind::IDENTIFIER) {
            continue;
        }
        if (t.text == name) {
            return {std::string(t.file), t.line, t.column};
        }
        if (t.text == "endmodule" && !t.is_escaped) {
            break;
        }
    }
    return {std::string(m.loc.file), m.loc.line, m.loc.column};
}

void report_renames(std::span<const hb::emit::name_mapping> renames,
                    std::span<const hb::verilog::token> tokens, const hb::verilog::module_decl &m,
                    std::string_view language, hb::common::diagnostic_engine &diagnostics)
{
    for (const hb::emit::name_mapping &renamed : renames) {
        diagnostics.report(
            hb::common::severity::WARNING, first_spelled(tokens, m, renamed.original),
            std::format("'{}' is renamed to '{}' in the generated {} (see --name-map)",
                        renamed.original, renamed.renamed, language),
            "RENAME");
    }
}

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

// Adds `unit` to `ordered`, after the units of its own file that it instantiates.
void place_unit(const vhdl_unit &unit, std::span<const vhdl_unit> units,
                const hb::verilog::module_map &modules,
                std::set<const hb::verilog::module_decl *> &placed,
                std::vector<const vhdl_unit *> &ordered)
{
    if (!placed.insert(unit.module).second) {
        return;
    }
    std::set<std::string_view> used;
    collect_used(unit.module->items, modules, used);
    for (const vhdl_unit &other : units) {
        if (other.file == unit.file && used.contains(other.module->name)) {
            place_unit(other, units, modules, placed, ordered);
        }
    }
    ordered.push_back(&unit);
}

// Whether some files each need another of them analysed first: no order of whole files works.
bool have_file_cycle(const std::vector<vhdl_unit> &units, const hb::verilog::module_map &modules)
{
    std::map<std::string_view, std::set<std::string_view>> needs;
    for (const vhdl_unit &unit : units) {
        std::set<std::string_view> used;
        collect_used(unit.module->items, modules, used);
        std::set<std::string_view> &of_file = needs[unit.file];
        for (std::string_view name : used) {
            std::string_view file = modules.at(name)->loc.file;
            if (file != unit.file) {
                of_file.insert(file);
            }
        }
    }
    // Take away each file that needs none still there, until none can be.
    for (bool is_taken = true; is_taken;) {
        is_taken = std::erase_if(needs, [&](const auto &entry) {
                       return std::ranges::none_of(entry.second, [&](std::string_view file) {
                           return needs.contains(file);
                       });
                   }) > 0;
    }
    return !needs.empty();
}

// '--style layout=per-source': each source's entities in one '.vhd', each after those it uses.
// A source with a module that wasn't converted gives no file at all.
void add_per_source(const std::vector<vhdl_unit> &units, const std::set<std::string> &unfinished,
                    const hb::verilog::module_map &modules, const hb::emit::style_options &style,
                    bool has_header, const std::filesystem::path &output_dir,
                    hb::common::diagnostic_engine &diagnostics,
                    std::vector<std::pair<std::filesystem::path, std::string>> &outputs)
{
    auto refuse = [&](std::string message) {
        diagnostics.report(hb::common::severity::ERROR, {"hdlbridge", 0, 0}, std::move(message));
    };
    if (have_file_cycle(units, modules)) {
        refuse("--style layout=per-source: the source files need each other, so no order of the "
               "VHDL files would analyse");
        return;
    }
    std::map<std::string, std::string> files; // output name to source
    for (const vhdl_unit &unit : units) {
        std::string name = std::filesystem::path(unit.file).stem().string() + ".vhd";
        auto [entry, is_new] = files.emplace(name, unit.file);
        if (!is_new && entry->second != unit.file) {
            refuse(std::format("--style layout=per-source: '{}' and '{}' would both be written "
                               "to '{}'",
                               entry->second, unit.file, name));
            return;
        }
    }
    std::set<const hb::verilog::module_decl *> placed;
    for (const auto &[name, file] : files) {
        if (unfinished.contains(file)) {
            continue;
        }
        std::vector<const vhdl_unit *> ordered;
        for (const vhdl_unit &unit : units) {
            if (unit.file == file) {
                place_unit(unit, units, modules, placed, ordered);
            }
        }
        std::string end_of_line = style.crlf ? "\r\n" : "\n";
        std::string text;
        for (char c : has_header ? hb::emit::vhdl_header(file) : std::string{}) {
            text += c == '\n' ? end_of_line : std::string(1, c);
        }
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            text += (i == 0 ? "" : end_of_line) + ordered[i]->text;
        }
        outputs.emplace_back(output_dir / name, std::move(text));
    }
}

// Options that can't apply to this conversion are refused rather than quietly ignored.
std::string refused_option(const options &opts, const resolved_settings &settings)
{
    if (std::string_view name = settings.refuse.first(); !name.empty()) {
        return std::format("--opt {}=error isn't implemented for Verilog input yet", name);
    }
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
        bool is_wanted = !settings.strip_comments || settings.keep_blank_lines;
        hb::common::comment_table *table = is_wanted ? &comments[input] : nullptr;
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

// The VHDL of each converted module, in the order the sources declare them.
std::vector<vhdl_unit> emit_modules(const std::vector<hb::verilog::module_decl *> &parsed,
                                    std::span<const hb::verilog::token> tokens,
                                    const hb::emit::ir_modules &lowered,
                                    const hb::emit::style_options &style, comment_map *comments,
                                    hb::common::diagnostic_engine &diagnostics,
                                    std::vector<hb::emit::name_mapping> &name_map)
{
    std::vector<vhdl_unit> units;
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
        report_renames(std::span(name_map).subspan(names_before), tokens, *m, "VHDL", diagnostics);
        if (diagnostics.error_count() == errors_before) {
            units.push_back({m, file, std::move(text)});
        }
    }
    return units;
}

hb::ir::verilog_options verilog_output_options(const resolved_settings &settings)
{
    hb::ir::array_ports arrays = hb::ir::array_ports::ERROR;
    if (settings.split_array_ports) {
        arrays = hb::ir::array_ports::SPLIT;
    } else if (settings.flatten_array_ports) {
        arrays = hb::ir::array_ports::FLATTEN;
    }
    return {arrays, settings.flatten_records, true};
}

// Like emit_modules, for Verilog-2005 or SV: each module is first rewritten into what Verilog can
// say, which spells out the signedness and widths the IR only records.
void emit_verilog_modules(const std::vector<hb::verilog::module_decl *> &parsed,
                          std::span<const hb::verilog::token> tokens,
                          const hb::emit::ir_modules &lowered, const resolved_settings &settings,
                          const hb::emit::style_options &style, comment_map *comments,
                          const std::filesystem::path &output_dir, hb::common::arena &arena,
                          hb::common::diagnostic_engine &diagnostics, bool is_sv,
                          std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                          std::vector<hb::emit::name_mapping> &name_map)
{
    std::string_view language = is_sv ? "SystemVerilog" : "Verilog";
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
            if (is_sv) {
                hb::ir::upgrade_for_systemverilog(rewritten, arena);
            }
            auto *emit = is_sv ? hb::emit::emit_upgraded : hb::emit::emit_verilog;
            hb::emit::verilog_result result =
                emit(rewritten, file, &name_map, style, comments ? &(*comments)[file] : nullptr);
            text = std::move(result.text);
            problems = std::move(result.errors);
        }
        for (const std::string &problem : problems) {
            diagnostics.report(
                hb::common::severity::ERROR, at,
                std::format("module '{}' can't be written as {}: {}", m->name, language, problem));
        }
        report_renames(std::span(name_map).subspan(names_before), tokens, *m, language,
                       diagnostics);
        if (diagnostics.error_count() == errors_before) {
            outputs.emplace_back(output_dir / (std::string(m->name) + (is_sv ? ".sv" : ".v")),
                                 std::move(text));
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
    bool to_vhdl = opts.to == target_language::VHDL;
    lower_options.matching_case =
        lower_options.matching_case && !is_vhdl93 && to_vhdl; // VHDL-2008's 'case?'
    lower_options.is_vhdl93 = is_vhdl93 && to_vhdl;
    lower_options.keeps_verilog = !to_vhdl;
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
    hb::emit::drop_incomplete(lowered);
    hb::emit::style_options style;
    style.indent_width = settings.indent_width;
    style.indent_char = settings.indent_char;
    style.crlf = settings.crlf;
    style.upper_keywords = settings.upper_keywords;
    style.vhdl93 = is_vhdl93;
    comment_map *kept = comments.empty() ? nullptr : &comments;
    if (to_vhdl) {
        style.header = settings.header && !settings.per_source; // once per file, not per unit
        style.end_labels = settings.end_labels;
        style.compact_ports = settings.compact_ports;
        style.align = settings.align;
        style.keep_blank_lines = settings.keep_blank_lines;
        style.line_width = settings.line_width;
        style.strip_comments = settings.strip_comments;
        std::vector<vhdl_unit> units =
            emit_modules(parsed, tokens, lowered, style, kept, diagnostics, name_map);
        if (settings.per_source) {
            std::set<std::string> unfinished = files_with_errors(diagnostics);
            for (const hb::verilog::module_decl *m : parsed) {
                bool is_wanted = opts.top_module.empty() || used.contains(m->name);
                if (is_wanted && !lowered.contains(m->name)) {
                    unfinished.emplace(m->loc.file);
                }
            }
            add_per_source(units, unfinished, modules, style, settings.header, output_dir,
                           diagnostics, outputs);
        } else {
            for (const vhdl_unit &unit : units) {
                std::string name = std::string(unit.module->name) + ".vhd";
                outputs.emplace_back(output_dir / name, unit.text);
            }
        }
    } else {
        emit_verilog_modules(parsed, tokens, lowered, settings, style, kept, output_dir, arena,
                             diagnostics, !to_verilog, outputs, name_map);
    }
    return all_loaded;
}

} // namespace hb::driver
