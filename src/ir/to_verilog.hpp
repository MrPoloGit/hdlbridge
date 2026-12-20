// to_verilog.hpp - rewrites an IR module into what Verilog-2005 can say.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "common/arena.hpp"
#include "ir/ir.hpp"

namespace hb::ir
{

// Something the rewrite leaves out or changes that the user should hear about.
struct lowering_warning {
    int line = 0;
    std::string text;
};

// Choices that change what the Verilog interface looks like.
enum class array_ports : std::uint8_t {
    ERROR,   // an array port cannot be written
    FLATTEN, // one vector
    SPLIT,   // one port per element
};

struct verilog_options {
    array_ports arrays = array_ports::ERROR; // '--opt array-port'
    bool flatten_records = false; // '--opt record=flatten': a record port is one port per field
    // Verilog input: a parameter-sized operand may be wider than its target for some values.
    bool casts_symbolic = false;
};

// Rewrites `m` into what Verilog-2005 can say, copying in the types of `packages`. Returns why it
// cannot be written as Verilog (empty means it can); what a rewrite leaves out goes to `warnings`.
// The rewrites are described in verilog_lowerer.hpp.
std::vector<std::string> lower_for_verilog(module &m, std::span<const type_package *const> packages,
                                           hb::common::arena &arena,
                                           std::vector<lowering_warning> &warnings,
                                           const verilog_options &options = {});

} // namespace hb::ir
