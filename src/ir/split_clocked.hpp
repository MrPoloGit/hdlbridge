// split_clocked.hpp - rewrites clocked processes into next-value logic and registers.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "common/arena.hpp"
#include "ir/ir.hpp"

namespace hb::ir
{

// '--opt clocked-process=split': each clocked process becomes a combinational one computing
// '<name>__next' and a clocked one that only resets and loads. Returns why any was left whole.
std::vector<std::string> split_clocked_processes(module &m, hb::common::arena &arena);

} // namespace hb::ir
