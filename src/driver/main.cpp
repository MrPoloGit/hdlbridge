// main.cpp - entry point: parses arguments and runs the pipeline.
// SPDX-License-Identifier: Apache-2.0
#include <cctype>
#include <filesystem>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "common/platform/write_atomic.hpp"
#include "common/source_manager.hpp"
#include "driver/args.hpp"
#include "driver/options_catalog.hpp"
#include "emit/sv_emitter.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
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
                 "See docs/PLAN.md section 5 for the full option reference.\n";
}

void print_version() { std::cout << "hdlbridge 0.0.0 (M2: VHDL to SystemVerilog)\n"; }

bool case_insensitive_equal(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// Only the VHDL front end exists so far (see docs/CHECKLIST.md); every
// input is parsed as VHDL regardless of its extension until the Verilog
// front end (M7) gives the driver something to dispatch on.
std::optional<hb::vhdl::design_file> parse_input(const std::string &path,
                                                 hb::common::source_manager &sources,
                                                 hb::common::arena &arena,
                                                 hb::common::diagnostic_engine &diagnostics)
{
    auto file_id = sources.load(path);
    if (!file_id) {
        std::cerr << "hdlbridge: error: " << path << ": cannot open file\n";
        return std::nullopt;
    }
    hb::vhdl::lexer lex(sources.text(*file_id), path, diagnostics);
    hb::vhdl::parser parser(lex, arena, diagnostics, path);
    return parser.parse_design_file();
}

// Case-insensitive lookup key: every package/constant registry below is
// keyed this way, matching VHDL's own case-insensitive identifiers.
std::string to_lower(std::string_view s)
{
    std::string r(s);
    for (char &c : r) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}

// The architecture to use for `entity`: the *last* one naming it, per
// plan.md section 5's `multi-arch` option default ("last is VHDL
// default binding") -- unless `--arch <entity>=<name>` names a
// different one, which is always an error (this project only ever
// converts the last-declared architecture of any entity, everywhere;
// see entity_signature's own doc comment in vhdl/lower.hpp), or
// `--opt multi-arch=error` is set and more than one architecture exists
// with no override to make the choice explicit. nullptr, with no
// diagnostic, if the entity has no architecture at all (a component/
// package-only entity: nothing to emit, not an error).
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
                hb::common::severity::error, {source_path, last->line, last->column},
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
            hb::common::severity::error, {source_path, entity.line, entity.column},
            std::format("entity '{}' has {} architectures and '--opt multi-arch=error' was "
                        "given; pick one explicitly with '--arch {}=<name>'",
                        entity.name, matches.size(), entity.name));
        return nullptr;
    }
    return last;
}

// Every package declared across all parsed inputs, folded to its
// constants. A package's declaration and body can be in different input
// files and in either order; only the order files are given on the
// command line stays insignificant here, nothing deeper (docs/CHECKLIST.
// md M4's "dependency search": entities still need their own architecture
// in the same file, but packages do not need to be in the same file, or
// even given before, the units that use them).
// Everything one package makes visible to a 'use' of it (docs/CHECKLIST.md
// M4's "NEORV32 whole core"): plain-integer constants, record-valued
// constants, record/array/enum types, function bodies and component
// declarations, each the same shape lower() already accepts from an
// architecture's own local declarations.
struct package_contents {
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    std::vector<hb::vhdl::type_decl> types;
    std::vector<hb::vhdl::function_decl> functions;
    std::vector<hb::vhdl::component_decl> components;
};

std::unordered_map<std::string, package_contents>
build_package_registry(const std::vector<std::pair<std::string, hb::vhdl::design_file>> &files,
                       hb::common::diagnostic_engine &diagnostics)
{
    std::unordered_map<std::string, const hb::vhdl::package_decl *> decls;
    std::unordered_map<std::string, std::string> decl_paths;
    std::unordered_map<std::string, const hb::vhdl::package_body *> bodies;

    for (const auto &[path, file] : files) {
        for (const hb::vhdl::package_decl *p : file.packages) {
            std::string key = to_lower(p->name);
            if (!decls.emplace(key, p).second) {
                diagnostics.report(hb::common::severity::error, {path, p->line, p->column},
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
        hb::vhdl::fold_package_constants(diagnostics, decl_paths[key], *decl, body,
                                         contents.constants, contents.record_constants);
        contents.types.assign(decl->types.begin(), decl->types.end());
        contents.functions.assign(decl->functions.begin(), decl->functions.end());
        contents.components.assign(decl->components.begin(), decl->components.end());
        if (body) {
            // A prototype's own body lives in the package body, matched
            // by name; a prototype with none left unresolved (lower()
            // then can't find a definition for a call to it, its own
            // clear error).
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

// Merges every package `uses` names (from one entity's or architecture's
// own 'use' clauses) into `out`; a name defined in more than one used
// package is last-one-wins, in `uses` order. Reports an error for a
// package name that isn't in `registry`.
void merge_used_packages(std::span<const hb::vhdl::use_ref> uses,
                         const std::unordered_map<std::string, package_contents> &registry,
                         const std::string &path, hb::common::diagnostic_engine &diagnostics,
                         package_contents &out)
{
    for (const hb::vhdl::use_ref &u : uses) {
        auto it = registry.find(to_lower(u.package_name));
        if (it == registry.end()) {
            diagnostics.report(hb::common::severity::error, {path, u.line, u.column},
                               std::format("use of undeclared package '{}'", u.package_name));
            continue;
        }
        for (const auto &[name, value] : it->second.constants) {
            out.constants[name] = value;
        }
        for (const auto &[name, value] : it->second.record_constants) {
            out.record_constants[name] = value;
        }
        out.types.insert(out.types.end(), it->second.types.begin(), it->second.types.end());
        out.functions.insert(out.functions.end(), it->second.functions.begin(),
                             it->second.functions.end());
        out.components.insert(out.components.end(), it->second.components.begin(),
                              it->second.components.end());
    }
}

// Lowers and emits every entity (with a matching architecture) in
// `file`, appending {output path, text} to `outputs`. Nothing is
// written to disk here: the caller only does that once every input has
// been processed without error, so a later error never leaves a
// previous file's half-converted output on disk.
void convert_to_sv(const hb::vhdl::design_file &file, const std::string &source_path,
                   const std::unordered_map<std::string, package_contents> &packages,
                   const hb::vhdl::entity_registry &entities,
                   const std::unordered_map<std::string, std::string> &arch_overrides,
                   const hb::vhdl::lower_options &lower_opts,
                   const hb::emit::style_options &style_opts, bool multi_arch_error,
                   const std::filesystem::path &output_dir, hb::common::arena &arena,
                   hb::common::diagnostic_engine &diagnostics,
                   std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                   std::vector<hb::emit::name_mapping> &name_map)
{
    for (const hb::vhdl::entity_decl *entity : file.entities) {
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
                            visible.record_constants, visible.components);
        if (!m) {
            continue; // lower() already reported why
        }
        std::size_t name_map_before = name_map.size();
        std::string sv = hb::emit::emit_systemverilog(*m, source_path, &name_map, style_opts);
        // '-Werror-RENAME' needs a real RENAME diagnostic to promote;
        // the emitter has no diagnostic_engine, so it's reported here,
        // as 'warning' since promotion only looks at that level.
        for (std::size_t i = name_map_before; i < name_map.size(); ++i) {
            diagnostics.report(
                hb::common::severity::warning, {source_path, 0, 0},
                std::format("'{}' is renamed to '{}' in the generated SV (see --name-map)",
                            name_map[i].original, name_map[i].renamed),
                "RENAME");
        }
        std::filesystem::path out_path = output_dir / (std::string(entity->name) + ".sv");
        outputs.emplace_back(std::move(out_path), std::move(sv));
    }
}

// A minimal, deterministic JSON report for `--name-map` (docs/PLAN.md
// section 5): the exact schema isn't fixed by the plan, so this picks
// the simplest thing that says what changed and why something might not
// match the source any more.
std::string format_name_map(const std::vector<hb::emit::name_mapping> &name_map)
{
    std::string out = "[\n";
    for (std::size_t i = 0; i < name_map.size(); ++i) {
        out += std::format("  {{\"from\": \"{}\", \"to\": \"{}\"}}", name_map[i].original,
                           name_map[i].renamed);
        out += (i + 1 < name_map.size()) ? ",\n" : "\n";
    }
    out += "]\n";
    return out;
}

std::string_view target_text(hb::driver::target_device target)
{
    return target == hb::driver::target_device::fpga ? "fpga" : "asic";
}

// A minimal, deterministic JSON report for `--report report.json`
// (docs/PLAN.md section 5): same spirit as `format_name_map` above --
// the plan doesn't fix an exact schema, so this is the simplest thing
// that says what the run was asked to do, what it produced, and how
// many diagnostics of each severity it reported. Written regardless of
// whether the run succeeded (a failed run's diagnostic counts are
// exactly the point of asking for a report of one).
std::string format_report(const hb::driver::options &opts,
                          const std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                          const hb::common::diagnostic_engine &diagnostics)
{
    std::size_t errors = 0;
    std::size_t warnings = 0;
    std::size_t notes = 0;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        switch (d.level) {
        case hb::common::severity::error:
            ++errors;
            break;
        case hb::common::severity::warning:
            ++warnings;
            break;
        case hb::common::severity::note:
            ++notes;
            break;
        }
    }
    std::string out = "{\n";
    out += "  \"target\": \"" + std::string(target_text(opts.target)) + "\",\n";
    out += "  \"inputs\": [\n";
    for (std::size_t i = 0; i < opts.inputs.size(); ++i) {
        out += std::format("    \"{}\"", opts.inputs[i]);
        out += (i + 1 < opts.inputs.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += "  \"outputs\": [\n";
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        out += std::format("    \"{}\"", outputs[i].first.string());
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
    if (result.opts.inputs.empty()) {
        std::cerr << "hdlbridge: error: no input files\n";
        return exit_usage_error;
    }
    if (!result.opts.lint_only && result.opts.to == hb::driver::target_language::none) {
        std::cerr << "hdlbridge: error: --to is required (unless --lint-only is given)\n";
        return exit_usage_error;
    }
    if (!result.opts.lint_only && result.opts.to != hb::driver::target_language::systemverilog) {
        std::cerr << "hdlbridge: error: only --to sv is implemented so far\n";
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
    lower_opts.asic_target = result.opts.target == hb::driver::target_device::asic;
    lower_opts.drop_asserts = settings.drop_asserts;
    lower_opts.drop_init_values = settings.drop_init_values;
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

    std::filesystem::path output_dir =
        result.opts.output_dir.empty() ? "." : std::filesystem::path(result.opts.output_dir);
    std::vector<std::pair<std::filesystem::path, std::string>> outputs;
    std::vector<hb::emit::name_mapping> name_map;

    // Every input is parsed before any of them is lowered: a package
    // dependency can live in a different file from the unit that uses
    // it, given in either order on the command line (docs/CHECKLIST.md
    // M4's "dependency search"), so the whole set of packages has to be
    // known before any entity's 'use' clauses can be resolved.
    bool all_loaded = true;
    std::vector<std::pair<std::string, hb::vhdl::design_file>> files;
    for (const std::string &input : result.opts.inputs) {
        std::optional<hb::vhdl::design_file> file = parse_input(input, sources, arena, diagnostics);
        if (!file) {
            all_loaded = false;
            continue;
        }
        files.emplace_back(input, std::move(*file));
    }
    if (all_loaded && !result.opts.lint_only && !diagnostics.has_errors()) {
        std::unordered_map<std::string, package_contents> packages =
            build_package_registry(files, diagnostics);
        // Every entity declared anywhere in the design, regardless of
        // which file: an architecture's own instance statements (M4's
        // "instances, port maps") may name one declared in any input,
        // given in any order, same as a package already can.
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
        if (!diagnostics.has_errors()) {
            for (const auto &[path, file] : files) {
                convert_to_sv(file, path, packages, entities, arch_overrides, lower_opts,
                              style_opts, settings.multi_arch_error, output_dir, arena, diagnostics,
                              outputs, name_map);
            }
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

    if (!all_loaded || diagnostics.has_errors()) {
        return exit_diagnostic_error;
    }
    if (result.opts.lint_only) {
        return exit_ok;
    }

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
    return exit_ok;
}
