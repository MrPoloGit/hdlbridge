// main.cpp - entry point: parses arguments and runs the pipeline.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <filesystem>
#include <format>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/case.hpp"
#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "common/json.hpp"
#include "common/platform/write_atomic.hpp"
#include "common/source_manager.hpp"
#include "common/version.hpp"
#include "driver/args.hpp"
#include "driver/control_file.hpp"
#include "driver/convert_verilog.hpp"
#include "ir/to_verilog.hpp"
#include "driver/options_catalog.hpp"
#include "emit/sv_emitter.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "ir/split_clocked.hpp"
#include "vhdl/parser.hpp"

namespace
{

constexpr int exit_ok = 0;
constexpr int exit_diagnostic_error = 1;
constexpr int exit_usage_error = 2;

void print_help()
{
    std::cout << "hdlbridge - convert between VHDL, Verilog and SystemVerilog\n"
                 "\n"
                 "Usage: hdlbridge --to <sv|verilog|vhdl> [options] <input...>\n"
                 "\n"
                 "An input ending '.hbc' is a control file: settings and warnings to turn off.\n"
                 "See docs/PLAN.md section 5 for the full option reference.\n";
}

void print_version()
{
    std::cout << "hdlbridge " << hb::common::VERSION
              << " (VHDL to SystemVerilog and Verilog, Verilog to VHDL)\n";
}

using hb::common::case_insensitive_equal;

// The input language follows the target: '--to vhdl' reads Verilog, everything else VHDL.
std::optional<hb::vhdl::design_file>
parse_input(const std::string &path, hb::common::source_manager &sources, hb::common::arena &arena,
            hb::common::diagnostic_engine &diagnostics, hb::common::comment_table *comments)
{
    auto file_id = sources.load(path);
    if (!file_id) {
        std::cerr << "hdlbridge: error: " << path << ": cannot open file\n";
        return std::nullopt;
    }
    hb::vhdl::lexer lex(sources.text(*file_id), path, diagnostics, comments);
    hb::vhdl::parser parser(lex, arena, diagnostics, path);
    return parser.parse_design_file();
}

// Case-insensitive lookup key: every package/constant registry below is
// keyed this way, matching VHDL's own case-insensitive identifiers.
using hb::common::json_text;
using hb::common::to_lower;

// The architecture for `entity`: the *last* one naming it (plan.md section 5 default binding).
// Errors: `--arch` naming another, or `--opt multi-arch=error` with several and no --arch.
// nullptr, with no diagnostic, if the entity has no architecture at all (package-only).
const hb::vhdl::architecture_decl *
resolve_architecture(const hb::vhdl::design_file &file, const hb::vhdl::entity_decl &entity,
                     const std::unordered_map<std::string, std::string> &arch_overrides,
                     bool multi_arch_error, const std::string &source_path,
                     hb::common::diagnostic_engine &diagnostics)
{
    std::vector<const hb::vhdl::architecture_decl *> matches;
    for (const hb::vhdl::architecture_decl *a : file.architectures) {
        if (case_insensitive_equal(a->entity_name, entity.name)) {
            matches.push_back(a);
        }
    }
    if (matches.empty()) {
        return nullptr;
    }
    const hb::vhdl::architecture_decl *last = matches.back();

    auto override_it = arch_overrides.find(to_lower(entity.name));
    if (override_it != arch_overrides.end()) {
        if (!case_insensitive_equal(last->name, override_it->second)) {
            diagnostics.report(
                hb::common::severity::ERROR, {source_path, last->line, last->column},
                std::format("--arch {}={}: only the last-declared architecture ('{}') is ever "
                            "converted (this project's 'multi-arch: last' default, docs/PLAN.md "
                            "section 5), so selecting any other one isn't supported",
                            entity.name, override_it->second, last->name));
            return nullptr;
        }
        return last;
    }
    if (matches.size() > 1 && multi_arch_error) {
        diagnostics.report(
            hb::common::severity::ERROR, {source_path, entity.line, entity.column},
            std::format("entity '{}' has {} architectures and '--opt multi-arch=error' was "
                        "given; pick one explicitly with '--arch {}=<name>'",
                        entity.name, matches.size(), entity.name));
        return nullptr;
    }
    return last;
}

// Every package across all parsed inputs, folded to its constants. A declaration and body may live
// in different files, in either order; command-line file order is irrelevant here
// (docs/CHECKLIST.md M4's "dependency search").
struct package_contents {
    std::string_view name; // as declared; empty for a merge of several
    std::string path;      // of the file declaring it
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    hb::vhdl::vector_constant_table vector_constants;
    std::vector<hb::vhdl::type_decl> types;
    std::vector<hb::vhdl::function_decl> functions;
    std::vector<hb::vhdl::component_decl> components;
};

std::unordered_map<std::string, package_contents>
build_package_registry(const std::vector<std::pair<std::string, hb::vhdl::design_file>> &files,
                       hb::common::diagnostic_engine &diagnostics)
{
    std::map<std::string, const hb::vhdl::package_decl *> decls; // ordered: it reports
    std::unordered_map<std::string, std::string> decl_paths;
    std::unordered_map<std::string, const hb::vhdl::package_body *> bodies;

    for (const auto &[path, file] : files) {
        for (const hb::vhdl::package_decl *p : file.packages) {
            std::string key = to_lower(p->name);
            if (!decls.emplace(key, p).second) {
                diagnostics.report(hb::common::severity::ERROR, {path, p->line, p->column},
                                   std::format("package '{}' is declared more than once", p->name));
                continue;
            }
            decl_paths[key] = path;
        }
        for (const hb::vhdl::package_body *b : file.package_bodies) {
            bodies[to_lower(b->name)] = b;
        }
    }

    std::unordered_map<std::string, package_contents> registry;
    for (const auto &[key, decl] : decls) {
        auto body_it = bodies.find(key);
        const hb::vhdl::package_body *body = body_it != bodies.end() ? body_it->second : nullptr;
        package_contents contents;
        contents.name = decl->name;
        contents.path = decl_paths[key];
        hb::vhdl::fold_package_constants(diagnostics, decl_paths[key], *decl, body,
                                         contents.constants, contents.record_constants,
                                         contents.vector_constants);
        contents.types.assign(decl->types.begin(), decl->types.end());
        contents.functions.assign(decl->functions.begin(), decl->functions.end());
        contents.components.assign(decl->components.begin(), decl->components.end());
        if (body) {
            // A prototype's body lives in the package body, matched by name. One with none left
            // unresolved is a clear error, since lower() can't find a definition for calls to it.
            for (hb::vhdl::function_decl &proto : contents.functions) {
                for (const hb::vhdl::function_decl &impl : body->functions) {
                    if (to_lower(impl.name) == to_lower(proto.name)) {
                        proto.locals = impl.locals;
                        proto.body = impl.body;
                        break;
                    }
                }
            }
        }
        registry.emplace(key, std::move(contents));
    }
    return registry;
}

// Merges every package `uses` names into `out`; on a name clash the last one wins (in `uses`
// order). Reports an error for a package name not in `registry`.
void merge_used_packages(std::span<const hb::vhdl::use_ref> uses,
                         const std::unordered_map<std::string, package_contents> &registry,
                         const std::string &path, hb::common::diagnostic_engine &diagnostics,
                         package_contents &out)
{
    for (const hb::vhdl::use_ref &u : uses) {
        auto it = registry.find(to_lower(u.package_name));
        if (it == registry.end()) {
            diagnostics.report(hb::common::severity::ERROR, {path, u.line, u.column},
                               std::format("use of undeclared package '{}'", u.package_name));
            continue;
        }
        for (const auto &[name, value] : it->second.constants) {
            out.constants[name] = value;
        }
        for (const auto &[name, value] : it->second.record_constants) {
            out.record_constants[name] = value;
        }
        for (const auto &[name, value] : it->second.vector_constants) {
            out.vector_constants.insert_or_assign(name, value);
        }
        out.types.insert(out.types.end(), it->second.types.begin(), it->second.types.end());
        out.functions.insert(out.functions.end(), it->second.functions.begin(),
                             it->second.functions.end());
        out.components.insert(out.components.end(), it->second.components.begin(),
                              it->second.components.end());
    }
}

// Whether `package` declares a type that needs an SV package of its own. An array type does not:
// it is written out inline wherever it is used.
bool has_named_types(const package_contents &package)
{
    return std::ranges::any_of(package.types,
                               [](const hb::vhdl::type_decl &t) { return !t.is_array; });
}

// Where `name` is first spelled after the first 'is' at or below `from_line` and before the next
// `stop` token. VHDL ignores case.
std::optional<hb::common::source_location> first_spelled(const std::string &path,
                                                         std::string_view name, int from_line,
                                                         hb::vhdl::token_kind stop)
{
    hb::common::source_manager sources;
    auto file_id = sources.load(path);
    if (!file_id) {
        return std::nullopt;
    }
    hb::common::diagnostic_engine scratch; // the parse already reported what the lexer finds
    hb::vhdl::lexer lex(sources.text(*file_id), path, scratch);
    bool is_inside = false;
    for (hb::vhdl::token t = lex.next(); t.kind != hb::vhdl::token_kind::END_OF_FILE;
         t = lex.next()) {
        if (!is_inside) {
            is_inside = t.line >= from_line && t.kind == hb::vhdl::token_kind::KW_IS;
        } else if (case_insensitive_equal(t.spelling, name)) {
            return hb::common::source_location{path, t.line, t.column};
        } else if (t.kind == stop) {
            break;
        }
    }
    return std::nullopt;
}

// A renamed name's declaration: in the entity, the architecture's declarations or a package it
// uses, else (a label, a loop variable) in the architecture's body.
hb::common::source_location
declaration_of(std::string_view name, const std::string &path, const hb::vhdl::entity_decl &entity,
               const hb::vhdl::architecture_decl &arch, std::span<const hb::vhdl::use_ref> uses,
               const std::unordered_map<std::string, package_contents> &packages)
{
    using hb::vhdl::token_kind;
    auto found = first_spelled(path, name, entity.line, token_kind::KW_END);
    if (!found) {
        found = first_spelled(path, name, arch.line, token_kind::KW_BEGIN);
    }
    for (std::size_t i = 0; !found && i < uses.size(); ++i) {
        auto it = packages.find(to_lower(uses[i].package_name));
        if (it != packages.end()) {
            found = first_spelled(it->second.path, name, 1, token_kind::END_OF_FILE);
        }
    }
    if (!found) {
        found = first_spelled(path, name, arch.line, token_kind::KW_ARCHITECTURE);
    }
    return found ? *found : hb::common::source_location{path, entity.line, 0};
}

// Makes `m` import the SV packages for the used packages' types, adding each package's file to
// `outputs` the first time one is needed.
void add_type_packages(hb::ir::module &m, std::span<const hb::vhdl::use_ref> uses,
                       const std::unordered_map<std::string, package_contents> &packages,
                       const hb::emit::style_options &style_opts, bool refuse_records,
                       const std::filesystem::path &output_dir, hb::common::arena &arena,
                       hb::common::diagnostic_engine &diagnostics,
                       std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                       std::vector<hb::emit::name_mapping> &name_map)
{
    std::vector<std::string_view> imports;
    for (const hb::vhdl::use_ref &u : uses) {
        auto it = packages.find(to_lower(u.package_name));
        if (it == packages.end() || !has_named_types(it->second) ||
            std::find(imports.begin(), imports.end(), it->second.name) != imports.end()) {
            continue;
        }
        const package_contents &package = it->second;
        imports.push_back(package.name);
        std::filesystem::path out_path = output_dir / (std::string(package.name) + ".sv");
        bool written = std::any_of(outputs.begin(), outputs.end(),
                                   [&](const auto &o) { return o.first == out_path; });
        if (written) {
            continue;
        }
        if (hb::ir::type_package *types = hb::vhdl::lower_package_types(
                arena, diagnostics, package.path, package.name, package.types, package.constants)) {
            if (refuse_records && !types->record_types.empty()) {
                diagnostics.report(
                    hb::common::severity::ERROR, {package.path, 0, 0},
                    std::format("--opt record=error: package '{}' declares a record type",
                                package.name));
                continue;
            }
            outputs.emplace_back(
                std::move(out_path),
                hb::emit::emit_type_package(*types, package.path, &name_map, style_opts));
        }
    }
    m.imports = hb::common::make_array<std::string_view>(arena, imports);
}

// The type packages the `uses` name, for Verilog output, which has no packages: their types are
// copied into each module instead.
std::vector<const hb::ir::type_package *>
used_type_packages(std::span<const hb::vhdl::use_ref> uses,
                   const std::unordered_map<std::string, package_contents> &packages,
                   hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics)
{
    std::vector<const hb::ir::type_package *> found;
    std::vector<std::string_view> seen;
    for (const hb::vhdl::use_ref &u : uses) {
        auto it = packages.find(to_lower(u.package_name));
        if (it == packages.end() || !has_named_types(it->second) ||
            std::find(seen.begin(), seen.end(), it->second.name) != seen.end()) {
            continue;
        }
        const package_contents &package = it->second;
        seen.push_back(package.name);
        if (hb::ir::type_package *types = hb::vhdl::lower_package_types(
                arena, diagnostics, package.path, package.name, package.types, package.constants)) {
            found.push_back(types);
        }
    }
    return found;
}

// Lowers and emits every entity (with a matching architecture) in `file`, appending {path, text}
// to `outputs`. Nothing touches disk here: each entity that fails is skipped individually (see
// each `continue` below), so a half-lowered entity never reaches `outputs` at all.
void convert_to_sv(const hb::vhdl::design_file &file, const std::string &source_path,
                   const std::unordered_map<std::string, package_contents> &packages,
                   const hb::vhdl::entity_registry &entities,
                   const std::unordered_map<std::string, std::string> &arch_overrides,
                   const hb::vhdl::lower_options &lower_opts,
                   const hb::emit::style_options &style_opts, bool multi_arch_error,
                   bool split_clocked, const hb::ir::verilog_options *verilog_options,
                   const hb::common::comment_table *comments,
                   const std::filesystem::path &output_dir, hb::common::arena &arena,
                   hb::common::diagnostic_engine &diagnostics,
                   std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                   std::vector<hb::emit::name_mapping> &name_map)
{
    // A parser-recovered error already in `diagnostics` for this exact file (e.g. an
    // unsupported declaration skipped over) taints every entity in it: lowering never sees
    // what was dropped, so a "successful" conversion here would risk silently wrong hardware.
    bool file_has_errors = false;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        if (d.level == hb::common::severity::ERROR && d.loc.file == source_path) {
            file_has_errors = true;
            break;
        }
    }
    for (const hb::vhdl::entity_decl *entity : file.entities) {
        std::size_t errors_before = diagnostics.error_count();
        const hb::vhdl::architecture_decl *arch = resolve_architecture(
            file, *entity, arch_overrides, multi_arch_error, source_path, diagnostics);
        if (!arch) {
            continue; // either no body at all, or resolve_architecture already reported why
        }
        package_contents visible;
        merge_used_packages(entity->used_packages, packages, source_path, diagnostics, visible);
        merge_used_packages(arch->used_packages, packages, source_path, diagnostics, visible);
        hb::ir::module *m =
            hb::vhdl::lower(arena, diagnostics, source_path, *entity, *arch, visible.constants,
                            entities, lower_opts, visible.types, visible.functions,
                            visible.record_constants, visible.components, visible.vector_constants);
        if (!m) {
            continue; // lower() already reported why
        }
        if (split_clocked) {
            for (const std::string &why : hb::ir::split_clocked_processes(*m, arena)) {
                diagnostics.report(hb::common::severity::WARNING, {source_path, 0, 0}, why,
                                   "SPLIT");
            }
        }
        std::size_t name_map_before = name_map.size();
        std::vector<hb::vhdl::use_ref> uses(entity->used_packages.begin(),
                                            entity->used_packages.end());
        uses.insert(uses.end(), arch->used_packages.begin(), arch->used_packages.end());
        std::string sv;
        bool verilog = verilog_options != nullptr;
        if (verilog) {
            std::vector<const hb::ir::type_package *> types =
                used_type_packages(uses, packages, arena, diagnostics);
            std::vector<hb::ir::lowering_warning> notes;
            std::vector<std::string> problems =
                hb::ir::lower_for_verilog(*m, types, arena, notes, *verilog_options);
            for (const hb::ir::lowering_warning &note : notes) {
                diagnostics.report(hb::common::severity::WARNING, {source_path, note.line, 0},
                                   note.text, "STRINGMSG");
            }
            if (problems.empty()) {
                hb::emit::verilog_result result =
                    hb::emit::emit_verilog(*m, source_path, &name_map, style_opts, comments);
                sv = std::move(result.text);
                problems = std::move(result.errors);
            }
            for (const std::string &problem : problems) {
                diagnostics.report(hb::common::severity::ERROR, {source_path, 0, 0},
                                   std::format("entity '{}' can't be written as Verilog: {}",
                                               entity->name, problem));
            }
        } else {
            add_type_packages(*m, uses, packages, style_opts, lower_opts.refuse.records, output_dir,
                              arena, diagnostics, outputs, name_map);
            sv = hb::emit::emit_systemverilog(*m, source_path, &name_map, style_opts, comments);
        }
        // '-Werror-RENAME' needs a real RENAME diagnostic to promote;
        // the emitter has no diagnostic_engine, so it's reported here,
        // as 'warning' since promotion only looks at that level.
        for (std::size_t i = name_map_before; i < name_map.size(); ++i) {
            diagnostics.report(
                hb::common::severity::WARNING,
                declaration_of(name_map[i].original, source_path, *entity, *arch, uses, packages),
                std::format("'{}' is renamed to '{}' in the generated {} (see --name-map)",
                            name_map[i].original, name_map[i].renamed, verilog ? "Verilog" : "SV"),
                "RENAME");
        }
        // Not written if this entity's own file had a parse error, or its own processing
        // raised one above (an undeclared used package, '-Werror-RENAME' promoting the RENAME
        // warning): still one atomic unit, matching M2's "none on incomplete conversion".
        if (file_has_errors || diagnostics.error_count() != errors_before) {
            continue;
        }
        std::filesystem::path out_path =
            output_dir / (std::string(entity->name) + (verilog ? ".v" : ".sv"));
        outputs.emplace_back(std::move(out_path), std::move(sv));
    }
}

// What each instantiation passes to each generic. Found by lowering every entity and keeping
// only that, repeated until stable: a value can pass down through several levels.
hb::vhdl::generic_value_map
collect_instance_generics(const std::vector<std::pair<std::string, hb::vhdl::design_file>> &files,
                          const std::unordered_map<std::string, package_contents> &packages,
                          const hb::vhdl::entity_registry &entities,
                          const std::unordered_map<std::string, std::string> &arch_overrides,
                          hb::vhdl::lower_options lower_opts, hb::common::arena &arena)
{
    constexpr int max_depth = 8;
    hb::vhdl::generic_value_map known;
    for (int pass = 0; pass < max_depth; ++pass) {
        hb::vhdl::generic_value_map observed;
        lower_opts.instance_generics = &known;
        lower_opts.observed_generics = &observed;
        for (const auto &[path, file] : files) {
            for (const hb::vhdl::entity_decl *entity : file.entities) {
                hb::common::diagnostic_engine scratch; // the real pass reports problems
                const hb::vhdl::architecture_decl *arch =
                    resolve_architecture(file, *entity, arch_overrides, false, path, scratch);
                if (!arch || arch->instances.size() + arch->blocks.size() +
                                     arch->for_generates.size() + arch->if_generates.size() ==
                                 0) {
                    continue;
                }
                package_contents visible;
                merge_used_packages(entity->used_packages, packages, path, scratch, visible);
                merge_used_packages(arch->used_packages, packages, path, scratch, visible);
                hb::vhdl::lower(arena, scratch, path, *entity, *arch, visible.constants, entities,
                                lower_opts, visible.types, visible.functions,
                                visible.record_constants, visible.components,
                                visible.vector_constants);
            }
        }
        if (observed == known) {
            break;
        }
        known = std::move(observed);
    }
    return known;
}

// The first two outputs whose paths differ only in capitals, which a Windows or macOS disk takes
// for one file.
std::optional<std::pair<std::string, std::string>>
clashing_outputs(const std::vector<std::pair<std::filesystem::path, std::string>> &outputs)
{
    std::map<std::string, std::string> seen; // lowercase path, then as written
    for (const auto &[path, text] : outputs) {
        std::string written = path.generic_string();
        auto [at, added] = seen.emplace(to_lower(written), written);
        if (!added && at->second != written) {
            return std::pair{at->second, written};
        }
    }
    return std::nullopt;
}

// Minimal, deterministic JSON for `--name-map`. The plan fixes no schema, so this says only what
// changed and why a name may no longer match the source.
std::string format_name_map(const std::vector<hb::emit::name_mapping> &name_map)
{
    // The same change in two modules is one entry: the entries don't say where.
    std::vector<std::string> entries;
    for (const hb::emit::name_mapping &renamed : name_map) {
        std::string entry = std::format(R"(  {{"from": "{}", "to": "{}"}})",
                                        json_text(renamed.original), json_text(renamed.renamed));
        if (std::ranges::find(entries, entry) == entries.end()) {
            entries.push_back(std::move(entry));
        }
    }
    std::string out = "[\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        out += entries[i] + (i + 1 < entries.size() ? ",\n" : "\n");
    }
    out += "]\n";
    return out;
}

bool is_verilog_file(const std::string &path)
{
    std::string ext = to_lower(std::filesystem::path(path).extension().string());
    return ext == ".v" || ext == ".sv" || ext == ".vh" || ext == ".svh";
}

bool is_systemverilog_file(const std::string &path)
{
    std::string ext = to_lower(std::filesystem::path(path).extension().string());
    return ext == ".sv" || ext == ".svh";
}

std::string_view target_text(hb::driver::target_device target)
{
    return target == hb::driver::target_device::FPGA ? "fpga" : "asic";
}

// Minimal, deterministic JSON for `--report`, same spirit as `format_name_map`: what the run was
// asked to do, what it produced, and diagnostic counts per severity. Written even on failure, since
// those counts are the point.
std::string format_report(const hb::driver::options &opts,
                          const std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                          const hb::common::diagnostic_engine &diagnostics)
{
    std::size_t errors = 0;
    std::size_t warnings = 0;
    std::size_t notes = 0;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        switch (d.level) {
        case hb::common::severity::ERROR:
            ++errors;
            break;
        case hb::common::severity::WARNING:
            ++warnings;
            break;
        case hb::common::severity::NOTE:
            ++notes;
            break;
        }
    }
    std::string out = "{\n";
    out += R"(  "target": ")" + std::string(target_text(opts.target)) + "\",\n";
    out += "  \"inputs\": [\n";
    for (std::size_t i = 0; i < opts.inputs.size(); ++i) {
        out += std::format("    \"{}\"", json_text(opts.inputs[i]));
        out += (i + 1 < opts.inputs.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += "  \"outputs\": [\n";
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        out += std::format("    \"{}\"", json_text(outputs[i].first.generic_string()));
        out += (i + 1 < outputs.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += std::format("  \"diagnostics\": {{\"errors\": {}, \"warnings\": {}, \"notes\": {}}}\n",
                       errors, warnings, notes);
    out += "}\n";
    return out;
}

} // namespace

int main(int argc, char **argv)
{
    std::vector<std::string> args(argv + 1, argv + argc); // NOLINT(*-pointer-arithmetic)
    hb::driver::parse_result result = hb::driver::parse_arguments(args);

    if (result.opts.show_help) {
        print_help();
        return exit_ok;
    }
    if (result.opts.show_version) {
        print_version();
        return exit_ok;
    }
    if (!result.ok()) {
        for (const std::string &error : result.errors) {
            std::cerr << "hdlbridge: error: " << error << '\n';
        }
        return exit_usage_error;
    }
    std::vector<std::string> control_errors;
    std::vector<hb::common::suppression> warnings_off =
        hb::driver::apply_control_files(result.opts, control_errors);
    if (!control_errors.empty()) {
        for (const std::string &error : control_errors) {
            std::cerr << "hdlbridge: error: " << error << '\n';
        }
        return exit_usage_error;
    }
    if (result.opts.inputs.empty()) {
        std::cerr << "hdlbridge: error: no input files\n";
        return exit_usage_error;
    }
    if (!result.opts.lint_only && result.opts.to == hb::driver::target_language::NONE) {
        std::cerr << "hdlbridge: error: --to is required (unless --lint-only is given)\n";
        return exit_usage_error;
    }
    bool is_to_vhdl = result.opts.to == hb::driver::target_language::VHDL;
    // '--to vhdl' reads Verilog; '--to verilog' reads whatever the inputs' extensions say.
    bool reads_verilog = is_to_vhdl || std::ranges::all_of(result.opts.inputs, is_verilog_file);
    if (!reads_verilog && std::ranges::any_of(result.opts.inputs, is_verilog_file)) {
        std::cerr << "hdlbridge: error: VHDL and Verilog inputs can't be converted together\n";
        return exit_usage_error;
    }
    if (reads_verilog && result.opts.to == hb::driver::target_language::SYSTEMVERILOG &&
        std::ranges::any_of(result.opts.inputs, is_systemverilog_file)) {
        std::cerr << "hdlbridge: error: --to sv takes VHDL or Verilog input, not SystemVerilog\n";
        return exit_usage_error;
    }
    if (!result.opts.lint_only && !is_to_vhdl &&
        result.opts.to != hb::driver::target_language::SYSTEMVERILOG &&
        result.opts.to != hb::driver::target_language::VERILOG) {
        std::cerr << "hdlbridge: error: only --to sv, verilog and vhdl are implemented so far\n";
        return exit_usage_error;
    }
    // Only the Verilog front end applies '-G'; ignored, it would leave the defaults in silence.
    if (!reads_verilog && !result.opts.generics.empty()) {
        std::cerr << "hdlbridge: error: -G isn't supported for VHDL input yet\n";
        return exit_usage_error;
    }
    std::vector<std::string> option_errors;
    hb::driver::resolved_settings settings =
        hb::driver::resolve_options(result.opts, option_errors);
    if (!option_errors.empty()) {
        for (const std::string &error : option_errors) {
            std::cerr << "hdlbridge: error: " << error << '\n';
        }
        return exit_usage_error;
    }
    // '--arch <entity>=<name>' (docs/PLAN.md section 5), keyed the same
    // case-insensitive way every other entity lookup in this file is.
    std::unordered_map<std::string, std::string> arch_overrides;
    for (const hb::driver::key_value &kv : result.opts.arch_overrides) {
        arch_overrides[to_lower(kv.key)] = kv.value;
    }
    hb::vhdl::lower_options lower_opts;
    lower_opts.asic_target = result.opts.target == hb::driver::target_device::ASIC;
    lower_opts.drop_asserts = settings.drop_asserts;
    lower_opts.drop_init_values = settings.drop_init_values;
    lower_opts.refuse = settings.refuse;
    hb::emit::style_options style_opts;
    style_opts.indent_width = settings.indent_width;
    style_opts.indent_char = settings.indent_char;
    style_opts.crlf = settings.crlf;

    hb::common::source_manager sources;
    hb::common::arena arena;
    hb::common::diagnostic_engine diagnostics;
    diagnostics.set_strict(result.opts.strict);
    diagnostics.set_no_fatal_warnings(result.opts.no_fatal_warnings);
    for (const std::string &code : result.opts.warn_disabled) {
        diagnostics.disable(code);
    }
    for (const std::string &code : result.opts.warn_promoted) {
        diagnostics.promote_to_error(code);
    }
    for (hb::common::suppression &off : warnings_off) {
        diagnostics.suppress(std::move(off));
    }

    std::filesystem::path output_dir =
        result.opts.output_dir.empty() ? "." : std::filesystem::path(result.opts.output_dir);
    std::vector<std::pair<std::filesystem::path, std::string>> outputs;
    std::vector<hb::emit::name_mapping> name_map;

    // Every input is parsed before any is lowered: a package may live in a different file than its
    // user, in either order (docs/CHECKLIST.md M4's "dependency search"), so all packages must be
    // known before any 'use' is resolved.
    bool all_loaded = true;
    std::vector<std::pair<std::string, hb::vhdl::design_file>> files;
    std::unordered_map<std::string, hb::common::comment_table> comments;
    if (reads_verilog) {
        all_loaded = hb::driver::convert_verilog(result.opts, settings, output_dir, arena,
                                                 diagnostics, outputs, name_map);
    }
    for (const std::string &input :
         reads_verilog ? std::vector<std::string>{} : result.opts.inputs) {
        std::optional<hb::vhdl::design_file> file =
            parse_input(input, sources, arena, diagnostics,
                        settings.strip_comments ? nullptr : &comments[input]);
        if (!file) {
            all_loaded = false;
            continue;
        }
        files.emplace_back(input, *file);
    }
    // Deliberately not gated on '!diagnostics.has_errors()': an unrelated error (e.g. a
    // package constant no entity here uses) must not block a different entity that itself
    // converts cleanly -- each entity is its own atomic unit (see convert_to_sv), not the run.
    if (all_loaded && !result.opts.lint_only && !reads_verilog) {
        std::unordered_map<std::string, package_contents> packages =
            build_package_registry(files, diagnostics);
        // Every entity in the design, from any input and in any order: an instance (M4's
        // "instances, port maps") may name one declared in any file, same as packages.
        std::vector<const hb::vhdl::entity_decl *> all_entities;
        std::vector<const hb::vhdl::architecture_decl *> all_architectures;
        for (const auto &[path, file] : files) {
            for (const hb::vhdl::entity_decl *entity : file.entities) {
                all_entities.push_back(entity);
            }
            for (const hb::vhdl::architecture_decl *arch : file.architectures) {
                all_architectures.push_back(arch);
            }
        }
        hb::vhdl::entity_registry entities =
            hb::vhdl::build_entity_registry(all_entities, all_architectures);
        std::optional<hb::ir::verilog_options> verilog_options;
        if (result.opts.to == hb::driver::target_language::VERILOG) {
            hb::ir::array_ports arrays = hb::ir::array_ports::ERROR;
            if (settings.split_array_ports) {
                arrays = hb::ir::array_ports::SPLIT;
            } else if (settings.flatten_array_ports) {
                arrays = hb::ir::array_ports::FLATTEN;
            }
            verilog_options = hb::ir::verilog_options{arrays, settings.flatten_records};
        }
        hb::vhdl::generic_value_map instance_generics =
            collect_instance_generics(files, packages, entities, arch_overrides, lower_opts, arena);
        lower_opts.instance_generics = &instance_generics;
        for (const auto &[path, file] : files) {
            convert_to_sv(file, path, packages, entities, arch_overrides, lower_opts, style_opts,
                          settings.multi_arch_error, settings.split_clocked,
                          verilog_options.has_value() ? &*verilog_options : nullptr,
                          settings.strip_comments ? nullptr : &comments[path], output_dir, arena,
                          diagnostics, outputs, name_map);
        }
    }
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        std::cerr << hb::common::format(d) << '\n';
    }

    if (!result.opts.report_path.empty()) {
        std::filesystem::path report_path(result.opts.report_path);
        if (!hb::common::platform::write_atomic(report_path,
                                                format_report(result.opts, outputs, diagnostics))) {
            std::cerr << "hdlbridge: error: " << report_path.string()
                      << ": cannot write report file\n";
            return exit_diagnostic_error;
        }
    }

    if (result.opts.lint_only) {
        return (!all_loaded || diagnostics.has_errors()) ? exit_diagnostic_error : exit_ok;
    }

    if (auto clash = clashing_outputs(outputs)) {
        std::cerr << "hdlbridge: error: " << clash->first << " and " << clash->second
                  << " differ only in capitals, so one would overwrite the other on Windows or "
                     "macOS; nothing written\n";
        return exit_diagnostic_error;
    }
    // Written even when other errors exist elsewhere: every entry in `outputs` already
    // converted cleanly on its own (see convert_to_sv). The exit code below still reflects
    // every error reported anywhere in the run.
    for (const auto &[path, text] : outputs) {
        if (!hb::common::platform::write_atomic(path, text)) {
            std::cerr << "hdlbridge: error: " << path.string() << ": cannot write output file\n";
            return exit_diagnostic_error;
        }
    }
    if (!result.opts.name_map_path.empty()) {
        std::filesystem::path map_path(result.opts.name_map_path);
        if (!hb::common::platform::write_atomic(map_path, format_name_map(name_map))) {
            std::cerr << "hdlbridge: error: " << map_path.string()
                      << ": cannot write name map file\n";
            return exit_diagnostic_error;
        }
    }
    return (!all_loaded || diagnostics.has_errors()) ? exit_diagnostic_error : exit_ok;
}
