// args.hpp - command-line argument parsing.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

namespace hb::driver
{

enum class target_language {
    NONE,
    SYSTEMVERILOG,
    VERILOG,
    VHDL,
};

enum class target_device {
    FPGA,
    ASIC,
};

struct key_value {
    std::string key;
    std::string value;
};

// Parsed command-line configuration. Values may originate from an
// argument file (-f/-F); control files (.hbc) are parsed separately, see
// control_file.hpp.
struct options {
    target_language to = target_language::NONE;
    std::string std_name;
    std::string top_module;
    target_device target = target_device::ASIC;

    std::vector<std::string> inputs;
    std::vector<std::string> control_files; // arguments ending '.hbc'
    std::string output_dir;

    std::vector<key_value> conv_options;
    std::vector<key_value> style_options;
    std::string style_preset;

    std::vector<key_value> generics;       // -G<name>=<value>
    std::vector<key_value> arch_overrides; // --arch entity=name
    std::vector<key_value> libraries;      // --lib name=files
    std::vector<key_value> defines;        // -D, +define+
    std::vector<std::string> search_dirs;  // --search-dir, -I, +incdir+
    std::vector<std::string> lib_dirs;     // -y
    std::vector<std::string> lib_exts;     // +libext+

    std::vector<std::string> warn_disabled;
    std::vector<std::string> warn_promoted;
    bool strict = false;
    bool no_fatal_warnings = false;

    bool lint_only = false;
    bool show_version = false;
    bool show_help = false;

    std::string report_path;
    std::string name_map_path;
};

struct parse_result {
    options opts;
    std::vector<std::string> errors;

    bool ok() const { return errors.empty(); }
};

// Parses argv (excluding argv[0]), expanding -f and -F argument files.
// -f resolves relative paths against the current directory, -F against the argument file's own
// directory (Verilator semantics).
[[nodiscard]] parse_result parse_arguments(const std::vector<std::string> &args);

} // namespace hb::driver
