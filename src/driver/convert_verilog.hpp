// convert_verilog.hpp - the Verilog to VHDL run: preprocess, parse, lower and emit.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "driver/args.hpp"
#include "driver/options_catalog.hpp"
#include "emit/sv_emitter.hpp"

namespace hb::driver
{

// Appends {path, text} to `outputs` for each module that converts cleanly; nothing is written
// here. All inputs are one compilation unit. False if an input couldn't be read.
bool convert_verilog(const options &opts, const resolved_settings &settings,
                     const std::filesystem::path &output_dir, hb::common::arena &arena,
                     hb::common::diagnostic_engine &diagnostics,
                     std::vector<std::pair<std::filesystem::path, std::string>> &outputs,
                     std::vector<hb::emit::name_mapping> &name_map);

} // namespace hb::driver
