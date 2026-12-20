// reports.hpp - what a run writes besides the converted files, and a check on their names.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/diagnostics.hpp"
#include "driver/args.hpp"
#include "emit/sv_emitter.hpp"

namespace hb::driver
{

using output_files = std::vector<std::pair<std::filesystem::path, std::string>>;

// The first two outputs whose paths differ only in capitals, which a Windows or macOS disk takes
// for one file.
std::optional<std::pair<std::string, std::string>> clashing_outputs(const output_files &outputs);

// The JSON of '--name-map': what was renamed.
std::string format_name_map(const std::vector<hb::emit::name_mapping> &name_map);

// The JSON of '--report': what the run was asked to do, what it produced and how it went.
std::string format_report(const options &opts, const output_files &outputs,
                          const hb::common::diagnostic_engine &diagnostics);

} // namespace hb::driver
