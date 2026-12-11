// lower.hpp - lowers one entity+architecture pair into an IR module.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "ir/ir.hpp"
#include "vhdl/ast.hpp"

namespace hb::vhdl
{

// A package's (or the merged set of a design unit's visible packages')
// integer constants, keyed by lowercase name. Only plain-integer
// constants are supported so far (docs/CHECKLIST.md M4): a value must
// fold, at package-parse time, to a literal, a reference to an
// already-folded constant, or +, -, *, / between those.
using constant_table = std::unordered_map<std::string, long long>;

// A record-typed package constant's own value (docs/CHECKLIST.md M4's
// "NEORV32 whole core"), kept as its raw, not-yet-lowered aggregate
// expression: only lower() itself (run on whichever architecture
// actually references it) has the record_types_ this aggregate needs
// resolved against, which a package-scoped function like
// fold_package_constants below never builds.
struct record_constant_info {
    std::string_view type_name;
    const expr *aggregate;
};
using record_constant_table = std::unordered_map<std::string, record_constant_info>;

// Folds every plain-integer 'constant' in `decl` into `out`, and every
// record-typed one (its value a named-field aggregate) into
// `out_records`. A deferred constant (no value in the declaration) is
// resolved from the matching name in `*body`, if given. Returns false,
// with a diagnostic per failing constant, if a value doesn't fold to a
// supported integer expression or a deferred constant has no value
// anywhere -- it does not stop at the first failure, so one bad
// constant doesn't hide others.
bool fold_package_constants(hb::common::diagnostic_engine &diagnostics,
                            const std::string &file_name, const package_decl &decl,
                            const package_body *body, constant_table &out,
                            record_constant_table &out_records);

// One entity's interface, for checking a direct entity instantiation
// elsewhere in the design against it (docs/CHECKLIST.md M4's "instances,
// port maps") -- built straight from its `entity_decl`, independent of
// whether its own architecture ever successfully lowers (a design with
// an error elsewhere already can't produce any output at all; see
// driver/main.cpp), and independent of which file declares it (every
// input file is one flat entity namespace, matching how a package name
// already works). Both lists are in declaration order (for positional
// association) and hold each name's original spelling. `architecture_names`
// is every architecture declared for this entity (always in the same
// file as the entity itself; unchanged M1 limitation), in declaration
// order -- empty for a component/package-only entity with none. Its
// last element is the one `driver/main.cpp`'s `find_architecture` (and
// this project's "multi-arch: last" default everywhere else) actually
// converts, so it is also the only one an explicit architecture
// selection (`entity_name(architecture_name)`) can legally name; see
// `lower_instance`'s use of it.
struct entity_signature {
    std::vector<std::string_view> generic_names;
    std::vector<std::string_view> port_names;
    std::vector<std::string_view> architecture_names;
};
using entity_registry = std::unordered_map<std::string, entity_signature>; // lowercase name

// Builds the registry lower() consults for every entity instantiation:
// one entry per `entities` item, keyed by its lowercased name, with
// `architectures` folded in (by matching `architecture_decl::entity_name`)
// to fill each entry's own `architecture_names`.
entity_registry build_entity_registry(std::span<const entity_decl *const> entities,
                                      std::span<const architecture_decl *const> architectures = {});

// The handful of `--opt`/`--target` settings lowering itself needs to
// consult (docs/PLAN.md section 5/6); resolving and validating the rest
// of the command line is the driver's job (driver/options_catalog.hpp),
// kept out of this front-end-agnostic-leaning file on purpose -- this
// struct only names the ones with a real effect on the IR lowering
// builds, each defaulting to this project's existing, pre-existing
// behavior so a caller that never heard of this struct still gets
// exactly what it always got.
struct lower_options {
    bool asic_target = true;       // '--target asic' (the default): warns about memory/
                                   // init-value signals needing a vendor macro
    bool drop_asserts = false;     // '--opt assert=drop': omit assert statements entirely
    bool drop_init_values = false; // '--opt init-value=drop': never emit an array's initializer
};

// Builds the IR for `architecture` (of `entity`). Semantic analysis
// (name resolution, type checking, clocked-vs-combinational process
// classification) happens here; the parser only builds syntax. Returns
// nullptr if the design uses anything not supported yet; diagnostics
// explain why, with file:line:column. `visible_constants` is every
// package constant this entity/architecture's 'use' clauses resolved to
// (see docs/CHECKLIST.md M4); it is consulted for range bounds and plain
// name references that aren't a port, signal or variable. `entities` is
// every entity declared anywhere in the design (see entity_registry
// above), consulted for the architecture's own instantiation statements,
// if any.
// `visible_types`/`visible_functions`/`visible_record_constants`/
// `visible_components` are a package's own types, functions, record
// constants and components, processed first as if declared locally.
hb::ir::module *lower(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                      const std::string &file_name, const entity_decl &entity,
                      const architecture_decl &architecture,
                      const constant_table &visible_constants = {},
                      const entity_registry &entities = {}, const lower_options &options = {},
                      std::span<const type_decl> visible_types = {},
                      std::span<const function_decl> visible_functions = {},
                      const record_constant_table &visible_record_constants = {},
                      std::span<const component_decl> visible_components = {});

} // namespace hb::vhdl
