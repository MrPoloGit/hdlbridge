// desugar.hpp - rewrites SystemVerilog modules into the plain Verilog the lowering reads.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "verilog/ast.hpp"

namespace hb::verilog
{

// Each module with its packages' items pulled in, structs and packed arrays as vectors, and
// enumerations as constants. A module that can't be rewritten is left out, after saying why.
// `flatten_ports`: unpacked array ports may become vectors ('--opt array-port=flatten').
std::vector<module_decl *> desugar(const std::vector<module_decl *> &modules,
                                   const std::vector<package_decl *> &packages,
                                   hb::common::arena &arena,
                                   hb::common::diagnostic_engine &diagnostics,
                                   bool flatten_ports = false);

} // namespace hb::verilog
