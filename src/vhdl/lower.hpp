// lower.hpp - lowers one entity+architecture pair into an IR module.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "ir/ir.hpp"
#include "vhdl/ast.hpp"
#include "vhdl/refusals.hpp"

namespace hb::vhdl
{

// A package's (or merged visible packages') integer constants, keyed by lowercase name. Only plain
// integers are supported (docs/CHECKLIST.md M4): a value must fold at package-parse time to a
// literal, an already-folded constant, or + - * / between those.
using constant_table = std::unordered_map<std::string, long long>;

// A record-typed package constant's raw, not-yet-lowered aggregate (docs/CHECKLIST.md M4's "NEORV32
// whole core"). Only lower() has the record_types_ needed to resolve it, which
// fold_package_constants never builds.
struct record_constant_info {
    std::string_view type_name;
    const expr *aggregate = nullptr;
};
using record_constant_table = std::unordered_map<std::string, record_constant_info>;

// Vector, bit and boolean package constants, keyed by lowercase name, `value` taken from the body
// if deferred. Each module that uses one declares it as a localparam.
using vector_constant_table = std::unordered_map<std::string, constant_decl>;

// Sorts `decl`'s constants: integers are folded into `out`; record and vector ones are kept
// unlowered in `out_records`/`out_vectors`. A deferred one takes its value from `*body`.
// Returns false with a diagnostic per failing constant (unfoldable, or deferred with no value).
bool fold_package_constants(hb::common::diagnostic_engine &diagnostics,
                            const std::string &file_name, const package_decl &decl,
                            const package_body *body, constant_table &out,
                            record_constant_table &out_records, vector_constant_table &out_vectors);

// One entity's interface, for checking a direct instantiation against it (docs/CHECKLIST.md M4).
// Built from its entity_decl alone. `architecture_names` is in declaration order; the last is
// converted (multi-arch: last), so only it may be named in an explicit selection.
struct entity_signature {
    std::string_view name; // as declared
    std::vector<std::string_view> generic_names;
    std::vector<std::string_view> port_names;
    std::vector<std::string_view> architecture_names;
    std::vector<const port_decl *> ports; // for the mode and default of each
};
using entity_registry = std::unordered_map<std::string, entity_signature>; // lowercase name

// Builds the registry lower() consults for every entity instantiation: one entry per `entities`
// item, keyed by lowercased name, with `architectures` matched by `architecture_decl::entity_name`
// to fill each entry's `architecture_names`.
entity_registry build_entity_registry(std::span<const entity_decl *const> entities,
                                      std::span<const architecture_decl *const> architectures = {});

// The values instantiations give each entity's generics: entity, then generic, both lowercase.
// nullopt marks a generic that instances disagree on, or whose actual can't be evaluated.
using generic_value_map =
    std::unordered_map<std::string, std::unordered_map<std::string, std::optional<long long>>>;

// The few `--opt`/`--target` settings lowering consults (docs/PLAN.md sections 5 and 6). The
// driver validates the rest (driver/options_catalog.hpp), keeping this file front-end agnostic.
// Each field defaults to the existing behavior, so an unaware caller gets what it always got.
struct lower_options {
    bool asic_target = true;       // '--target asic' (the default): warns about memory/
                                   // init-value signals needing a vendor macro
    bool drop_asserts = false;     // '--opt assert=drop': omit assert statements entirely
    bool drop_init_values = false; // '--opt init-value=drop': never emit an array's initializer
    refusals refuse;               // the '--opt <name>=error' choices
    // Where conversion must pick a structure, these values win over a generic's default.
    const generic_value_map *instance_generics = nullptr;
    generic_value_map *observed_generics = nullptr; // filled from the instances lowered
};

// Builds the IR for `architecture` (of `entity`): name resolution, types, process classification.
// Returns nullptr if anything is unsupported. `visible_constants` (from 'use') serves bounds;
// `entities` serves instantiations. `visible_*` package items are processed first, as if local.
hb::ir::module *lower(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                      const std::string &file_name, const entity_decl &entity,
                      const architecture_decl &architecture,
                      const constant_table &visible_constants = {},
                      const entity_registry &entities = {}, const lower_options &options = {},
                      std::span<const type_decl> visible_types = {},
                      std::span<const function_decl> visible_functions = {},
                      const record_constant_table &visible_record_constants = {},
                      std::span<const component_decl> visible_components = {},
                      const vector_constant_table &visible_vector_constants = {});

// The enumeration and record types of one package, lowered on their own for its SV package.
// `constants` are the package's own, for bounds. Returns nullptr after reporting why.
hb::ir::type_package *lower_package_types(hb::common::arena &arena,
                                          hb::common::diagnostic_engine &diagnostics,
                                          const std::string &file_name, std::string_view name,
                                          std::span<const type_decl> types,
                                          const constant_table &constants);

} // namespace hb::vhdl
