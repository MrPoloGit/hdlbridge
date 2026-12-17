// upgrade.hpp - says in SystemVerilog what Verilog could only imply: 'enum' and 'unique case'.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "common/arena.hpp"
#include "ir/ir.hpp"

namespace hb::ir
{

// For SystemVerilog output of Verilog input, after `lower_for_verilog`; neither changes what `m`
// does. Signals that only ever hold named constants get an 'enum' type of those constants, and a
// 'case' is marked unique where exactly one of its branches is bound to match.
void upgrade_for_systemverilog(module &m, hb::common::arena &arena);

} // namespace hb::ir
