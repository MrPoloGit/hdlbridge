// reports.cpp - what a run writes besides the converted files, and a check on their names.
// SPDX-License-Identifier: Apache-2.0
#include "driver/reports.hpp"

#include <algorithm>
#include <format>
#include <map>

#include "common/case.hpp"
#include "common/json.hpp"

namespace hb::driver
{

namespace
{

using hb::common::json_text;
using hb::common::to_lower;

std::string_view target_text(target_device target)
{
    return target == target_device::FPGA ? "fpga" : "asic";
}

} // namespace

// The first two outputs whose paths differ only in capitals, which a Windows or macOS disk takes
// for one file.
std::optional<std::pair<std::string, std::string>> clashing_outputs(const output_files &outputs)
{
    std::map<std::string, std::string> seen; // lowercase path, then as written
    for (const auto &[path, text] : outputs) {
        std::string written = path.generic_string();
        auto [at, added] = seen.emplace(to_lower(written), written);
        if (!added && at->second != written) {
            return std::pair{at->second, written};
        }
    }
    return std::nullopt;
}

// Minimal, deterministic JSON for `--name-map`. The plan fixes no schema, so this says only what
// changed and why a name may no longer match the source.
std::string format_name_map(const std::vector<hb::emit::name_mapping> &name_map)
{
    // The same change in two modules is one entry: the entries don't say where.
    std::vector<std::string> entries;
    for (const hb::emit::name_mapping &renamed : name_map) {
        std::string entry = std::format(R"(  {{"from": "{}", "to": "{}"}})",
                                        json_text(renamed.original), json_text(renamed.renamed));
        if (std::ranges::find(entries, entry) == entries.end()) {
            entries.push_back(std::move(entry));
        }
    }
    std::string out = "[\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        out += entries[i] + (i + 1 < entries.size() ? ",\n" : "\n");
    }
    out += "]\n";
    return out;
}

// Minimal, deterministic JSON for `--report`, same spirit as `format_name_map`: what the run was
// asked to do, what it produced, and diagnostic counts per severity. Written even on failure, since
// those counts are the point.
std::string format_report(const options &opts, const output_files &outputs,
                          const hb::common::diagnostic_engine &diagnostics)
{
    std::size_t errors = 0;
    std::size_t warnings = 0;
    std::size_t notes = 0;
    for (const hb::common::diagnostic &d : diagnostics.diagnostics()) {
        switch (d.level) {
        case hb::common::severity::ERROR:
            ++errors;
            break;
        case hb::common::severity::WARNING:
            ++warnings;
            break;
        case hb::common::severity::NOTE:
            ++notes;
            break;
        }
    }
    std::string out = "{\n";
    out += R"(  "target": ")" + std::string(target_text(opts.target)) + "\",\n";
    out += "  \"inputs\": [\n";
    for (std::size_t i = 0; i < opts.inputs.size(); ++i) {
        out += std::format("    \"{}\"", json_text(opts.inputs[i]));
        out += (i + 1 < opts.inputs.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += "  \"outputs\": [\n";
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        out += std::format("    \"{}\"", json_text(outputs[i].first.generic_string()));
        out += (i + 1 < outputs.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += std::format("  \"diagnostics\": {{\"errors\": {}, \"warnings\": {}, \"notes\": {}}}\n",
                       errors, warnings, notes);
    out += "}\n";
    return out;
}

} // namespace hb::driver
