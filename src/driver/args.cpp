// args.cpp - command-line argument parsing.
// SPDX-License-Identifier: Apache-2.0
#include "driver/args.hpp"

#include "common/case.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>

#include "common/source_manager.hpp"

namespace hb::driver
{

namespace
{

// Directory that relative paths in this argument rebase against, or nullopt to leave them as typed.
// nullopt is the common case (plain argument, or one from inside a -f file); only -F rebases,
// onto its own argument file's directory.
struct raw_token {
    std::string text;
    std::optional<std::filesystem::path> base_dir;
};

std::vector<std::string> read_file_tokens(const std::filesystem::path &file_path,
                                          std::vector<std::string> &errors)
{
    std::ifstream stream(file_path);
    if (!stream) {
        errors.push_back(std::format("{}: cannot open argument file", file_path.string()));
        return {};
    }
    std::vector<std::string> tokens;
    std::string line;
    while (std::getline(stream, line)) {
        std::istringstream line_stream(std::string(hb::common::without_bom(line)));
        std::string word;
        while (line_stream >> word) {
            if (word.starts_with('#')) {
                break;
            }
            tokens.push_back(word);
        }
    }
    return tokens;
}

void expand_tokens(const std::vector<std::string> &args,
                   const std::optional<std::filesystem::path> &base_dir,
                   std::vector<raw_token> &out, std::vector<std::string> &errors, int depth)
{
    if (depth > 32) {
        errors.emplace_back("-f/-F argument files nested too deeply (possible cycle)");
        return;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &arg = args[i];
        if (arg != "-f" && arg != "-F") {
            out.emplace_back(arg, base_dir);
            continue;
        }
        if (i + 1 >= args.size()) {
            errors.push_back(std::format("{}: missing file name", arg));
            break;
        }
        const std::string &file_arg = args[++i];
        std::filesystem::path file_path =
            base_dir ? (*base_dir / file_arg) : std::filesystem::path(file_arg);
        std::vector<std::string> file_tokens = read_file_tokens(file_path, errors);
        std::optional<std::filesystem::path> next_base =
            arg == "-F" ? std::optional(file_path.parent_path()) : base_dir;
        expand_tokens(file_tokens, next_base, out, errors, depth + 1);
    }
}

std::string resolve_path(const raw_token &token)
{
    std::filesystem::path p(token.text);
    if (p.is_absolute() || !token.base_dir) {
        return token.text;
    }
    return (*token.base_dir / p).lexically_normal().string();
}

std::optional<key_value> split_key_value(const std::string &text)
{
    std::size_t eq = text.find('=');
    if (eq == std::string::npos) {
        return std::nullopt;
    }
    return key_value{text.substr(0, eq), text.substr(eq + 1)};
}

// Consumes and returns the token following tokens[i] (which must be the
// flag named `flag`), advancing i. Records an error and returns nullopt
// if there is no such token.
std::optional<std::string> take_value(const std::vector<raw_token> &tokens, std::size_t &i,
                                      const std::string &flag, parse_result &result)
{
    if (i + 1 >= tokens.size()) {
        result.errors.push_back(std::format("{}: missing value", flag));
        return std::nullopt;
    }
    return tokens[++i].text;
}

std::vector<std::string> split_plus_list(const std::string &text)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t plus = text.find('+', start);
        std::string part =
            text.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        if (!part.empty()) {
            parts.push_back(std::move(part));
        }
        if (plus == std::string::npos) {
            break;
        }
        start = plus + 1;
    }
    return parts;
}

bool parse_conversion_option(const std::vector<raw_token> &tokens, std::size_t &i,
                             parse_result &result)
{
    const std::string &text = tokens[i].text;
    options &opts = result.opts;

    if (text == "--to") {
        auto value = take_value(tokens, i, text, result);
        if (!value) {
            return true;
        }
        if (*value == "sv" || *value == "systemverilog") {
            opts.to = target_language::SYSTEMVERILOG;
        } else if (*value == "verilog" || *value == "v") {
            opts.to = target_language::VERILOG;
        } else if (*value == "vhdl") {
            opts.to = target_language::VHDL;
        } else {
            result.errors.push_back(std::format("--to: unknown target '{}'", *value));
        }
        return true;
    }
    if (text == "--std") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.std_name = *value;
        }
        return true;
    }
    if (text == "--top-module") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.top_module = *value;
        }
        return true;
    }
    if (text == "--target") {
        auto value = take_value(tokens, i, text, result);
        if (!value) {
            return true;
        }
        if (*value == "fpga") {
            opts.target = target_device::FPGA;
        } else if (*value == "asic") {
            opts.target = target_device::ASIC;
        } else {
            result.errors.push_back(std::format("--target: unknown device '{}'", *value));
        }
        return true;
    }
    if (text == "-o") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.output_dir = resolve_path(raw_token{*value, tokens[i].base_dir});
        }
        return true;
    }
    if (text == "--style-preset") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.style_preset = *value;
        }
        return true;
    }
    if (text == "--opt" || text == "--style") {
        auto value = take_value(tokens, i, text, result);
        if (!value) {
            return true;
        }
        auto kv = split_key_value(*value);
        if (!kv) {
            result.errors.push_back(std::format("{}: expected key=value, got '{}'", text, *value));
            return true;
        }
        auto &list = text == "--opt" ? opts.conv_options : opts.style_options;
        list.push_back(std::move(*kv));
        return true;
    }
    return false;
}

bool parse_source_option(const std::vector<raw_token> &tokens, std::size_t &i, parse_result &result)
{
    const std::string &text = tokens[i].text;
    options &opts = result.opts;

    if (text.starts_with("-G") && text.size() > 2) {
        if (auto kv = split_key_value(text.substr(2))) {
            opts.generics.push_back(std::move(*kv));
        } else {
            result.errors.push_back(std::format("-G: expected name=value, got '{}'", text));
        }
        return true;
    }
    if (text == "--arch" || text == "--lib") {
        auto value = take_value(tokens, i, text, result);
        if (!value) {
            return true;
        }
        auto kv = split_key_value(*value);
        if (!kv) {
            result.errors.push_back(std::format("{}: expected key=value, got '{}'", text, *value));
            return true;
        }
        auto &list = text == "--arch" ? opts.arch_overrides : opts.libraries;
        list.push_back(std::move(*kv));
        return true;
    }
    if (text == "--search-dir") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.search_dirs.push_back(resolve_path(raw_token{*value, tokens[i].base_dir}));
        }
        return true;
    }
    if (text == "-y") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.lib_dirs.push_back(resolve_path(raw_token{*value, tokens[i].base_dir}));
        }
        return true;
    }
    if (text.starts_with("-I") && text.size() > 2) {
        opts.search_dirs.push_back(resolve_path(raw_token{text.substr(2), tokens[i].base_dir}));
        return true;
    }
    if (text.starts_with("+incdir+")) {
        opts.search_dirs.push_back(resolve_path(raw_token{text.substr(8), tokens[i].base_dir}));
        return true;
    }
    if (text.starts_with("-D") && text.size() > 2) {
        std::string rest = text.substr(2);
        opts.defines.push_back(split_key_value(rest).value_or(key_value{rest, ""}));
        return true;
    }
    if (text.starts_with("+define+")) {
        std::string rest = text.substr(8);
        opts.defines.push_back(split_key_value(rest).value_or(key_value{rest, ""}));
        return true;
    }
    if (text.starts_with("+libext+")) {
        for (std::string &ext : split_plus_list(text.substr(8))) {
            opts.lib_exts.push_back(std::move(ext));
        }
        return true;
    }
    return false;
}

bool parse_warning_option(const std::vector<raw_token> &tokens, std::size_t &i,
                          parse_result &result)
{
    const std::string &text = tokens[i].text;
    options &opts = result.opts;
    (void)i;

    if (text == "-Wall") {
        return true; // all warnings are enabled by default; nothing to record
    }
    if (text == "-Wno-fatal") {
        opts.no_fatal_warnings = true;
        return true;
    }
    if (text == "--strict") {
        opts.strict = true;
        return true;
    }
    if (text.starts_with("-Wno-") && text.size() > 5) {
        opts.warn_disabled.push_back(text.substr(5));
        return true;
    }
    if (text.starts_with("-Wwarn-") && text.size() > 7) {
        std::erase(opts.warn_disabled, text.substr(7));
        return true;
    }
    if (text.starts_with("-Werror-") && text.size() > 8) {
        opts.warn_promoted.push_back(text.substr(8));
        return true;
    }
    return false;
}

bool parse_misc_option(const std::vector<raw_token> &tokens, std::size_t &i, parse_result &result)
{
    const std::string &text = tokens[i].text;
    options &opts = result.opts;

    if (text == "--lint-only") {
        opts.lint_only = true;
        return true;
    }
    if (text == "--report") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.report_path = resolve_path(raw_token{*value, tokens[i].base_dir});
        }
        return true;
    }
    if (text == "--name-map") {
        auto value = take_value(tokens, i, text, result);
        if (value) {
            opts.name_map_path = resolve_path(raw_token{*value, tokens[i].base_dir});
        }
        return true;
    }
    if (text == "--version") {
        opts.show_version = true;
        return true;
    }
    if (text == "--help") {
        opts.show_help = true;
        return true;
    }
    return false;
}

void parse_token(const std::vector<raw_token> &tokens, std::size_t &i, parse_result &result)
{
    const std::string &text = tokens[i].text;

    if (parse_conversion_option(tokens, i, result) || parse_source_option(tokens, i, result) ||
        parse_warning_option(tokens, i, result) || parse_misc_option(tokens, i, result)) {
        return;
    }
    if (text.starts_with('-') || text.starts_with('+')) {
        result.errors.push_back(std::format("unknown argument '{}'", text));
        return;
    }
    std::string path = resolve_path(tokens[i]);
    bool is_control = hb::common::to_lower(path).ends_with(".hbc");
    (is_control ? result.opts.control_files : result.opts.inputs).push_back(std::move(path));
}

} // namespace

parse_result parse_arguments(const std::vector<std::string> &args)
{
    parse_result result;
    std::vector<raw_token> tokens;
    expand_tokens(args, std::nullopt, tokens, result.errors, 0);

    for (std::size_t i = 0; i < tokens.size(); ++i) {
        parse_token(tokens, i, result);
    }
    return result;
}

} // namespace hb::driver
