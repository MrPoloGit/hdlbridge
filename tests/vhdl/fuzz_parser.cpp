// fuzz_parser.cpp - libFuzzer harness for the whole pipeline: success means no crash or hang.
// `make fuzz` (Clang only) uses a scratch copy of tests/vhdl/corpus, which libFuzzer writes to.
// SPDX-License-Identifier: Apache-2.0
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "common/case.hpp"
#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "vhdl/parser.hpp"

namespace
{

using hb::common::case_insensitive_equal;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    std::string_view text(reinterpret_cast<const char *>(data), size); // NOLINT(*-reinterpret-cast)
    hb::common::diagnostic_engine diagnostics;
    hb::common::arena arena;
    hb::vhdl::lexer lex(text, "fuzz.vhd", diagnostics);
    hb::vhdl::parser parser(lex, arena, diagnostics, "fuzz.vhd");
    hb::vhdl::design_file file = parser.parse_design_file();

    if (diagnostics.has_errors()) {
        return 0;
    }
    for (const hb::vhdl::entity_decl *entity : file.entities) {
        const hb::vhdl::architecture_decl *arch = nullptr;
        for (const hb::vhdl::architecture_decl *a : file.architectures) {
            if (case_insensitive_equal(a->entity_name, entity->name)) {
                arch = a;
            }
        }
        if (!arch) {
            continue;
        }
        hb::ir::module *m = hb::vhdl::lower(arena, diagnostics, "fuzz.vhd", *entity, *arch);
        if (m) {
            hb::emit::emit_systemverilog(*m, "fuzz.vhd");
        }
    }
    return 0;
}
