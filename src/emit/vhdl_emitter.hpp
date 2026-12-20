// vhdl_emitter.hpp - renders an IR module as VHDL-2008, or 93.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "common/comments.hpp"
#include "emit/sv_emitter.hpp"
#include "ir/ir.hpp"

namespace hb::emit
{

// Every module being converted by name: an instance needs its child's port types.
using ir_modules = std::map<std::string_view, const hb::ir::module *>;

// Takes out every module that instantiates one missing from 'modules', however deep: none can be
// written, since an instance takes its port types from its child.
void drop_incomplete(ir_modules &modules);

// The comment an output file starts with, its blank line included.
std::string vhdl_header(std::string_view source_file);

// The IR must carry widths on its expressions, as the Verilog front end builds it.
std::string emit_vhdl(const hb::ir::module &module, std::string_view source_file,
                      const ir_modules &modules, std::vector<name_mapping> *name_map = nullptr,
                      const style_options &style = {},
                      const hb::common::comment_table *comments = nullptr);

} // namespace hb::emit
