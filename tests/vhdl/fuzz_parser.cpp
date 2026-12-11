// fuzz_parser.cpp - libFuzzer harness for the VHDL lexer, parser,
// lowering and SystemVerilog emission.
// SPDX-License-Identifier: Apache-2.0
//
// Feeds arbitrary bytes through the whole pipeline; success means no
// crash, no sanitizer report and no hang, not a correct conversion.
// Build and run with `make fuzz` (Clang only: libFuzzer ships in
// compiler-rt, not in GCC). That copies tests/vhdl/corpus's hand-written
// seeds into a build-directory scratch corpus first: libFuzzer writes
// every interesting input it finds back into whatever corpus directory
// it's given, so the seed directory itself is never passed directly.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "vhdl/parser.hpp"

namespace
{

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
