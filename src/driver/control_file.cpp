// control_file.cpp - .hbc control file parsing.
// SPDX-License-Identifier: Apache-2.0
#include "driver/control_file.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>

#include "common/source_manager.hpp"
#include "driver/options_catalog.hpp"

namespace hb::driver
{

namespace
{

// Words and "quoted words", up to a '#' that starts one. False for a quote left open.
bool tokenize_line(const std::string &line, std::vector<std::string> &tokens)
{
    std::size_t i = 0;
    while (i < line.size()) {
        if (std::isspace(static_cast<unsigned char>(line[i])) != 0) {
            ++i;
        } else if (line[i] == '#') {
            break;
        } else if (line[i] == '"') {
            std::size_t end = line.find('"', i + 1);
            if (end == std::string::npos) {
                return false;
            }
            tokens.push_back(line.substr(i + 1, end - i - 1));
            i = end + 1;
        } else {
            std::size_t start = i;
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])) == 0) {
                ++i;
            }
            tokens.push_back(line.substr(start, i - start));
        }
    }
    return true;
}

using flag_map = std::map<std::string, std::string, std::less<>>;

// The '-flag value' pairs after the keyword. A flag not in `allowed` is an error: passed over, a
// misspelt scope would leave the directive applying everywhere.
std::optional<flag_map> read_flags(const std::string &where, const std::vector<std::string> &tokens,
                                   std::initializer_list<std::string_view> allowed,
                                   control_file_result &result)
{
    flag_map flags;
    for (std::size_t i = 1; i < tokens.size(); i += 2) {
        const std::string &flag = tokens[i];
        std::string problem;
        if (std::ranges::find(allowed, flag) == allowed.end()) {
            problem = std::format("'{}' doesn't take '{}'", tokens.front(), flag);
        } else if (i + 1 == tokens.size()) {
            problem = std::format("'{}' needs a value", flag);
        } else if (!flags.emplace(flag, tokens[i + 1]).second) {
            problem = std::format("'{}' is given twice", flag);
        }
        if (!problem.empty()) {
            result.errors.push_back(std::format("{}: {}", where, problem));
            return std::nullopt;
        }
    }
    return flags;
}

std::string value_of(const flag_map &flags, std::string_view flag)
{
    auto found = flags.find(flag);
    return found == flags.end() ? std::string{} : found->second;
}

void parse_set(const std::string &where, const std::vector<std::string> &tokens,
               control_directive directive, control_file_result &result)
{
    auto flags = read_flags(where, tokens, {"-opt", "-style", "-value", "-unit", "-file"}, result);
    if (!flags) {
        return;
    }
    bool is_opt = flags->contains("-opt");
    if (is_opt == flags->contains("-style")) {
        result.errors.push_back(
            std::format("{}: 'set' needs exactly one of -opt or -style", where));
        return;
    }
    if (!flags->contains("-value")) {
        result.errors.push_back(std::format("{}: 'set' needs -value", where));
        return;
    }
    directive.type = is_opt ? control_directive::kind::SET_OPT : control_directive::kind::SET_STYLE;
    directive.name = value_of(*flags, is_opt ? "-opt" : "-style");
    directive.value = value_of(*flags, "-value");
    directive.unit = value_of(*flags, "-unit");
    directive.file_glob = value_of(*flags, "-file");
    result.directives.push_back(std::move(directive));
}

// "7" or "40-62", as the first and last line.
std::optional<std::pair<int, int>> parse_lines(std::string_view text)
{
    std::size_t dash = text.find('-');
    auto number = [](std::string_view digits) {
        int value = 0;
        const char *end = std::to_address(digits.end());
        auto [ptr, ec] = std::from_chars(digits.data(), end, value);
        return ec == std::errc{} && ptr == end ? value : 0;
    };
    int first = number(text.substr(0, dash));
    int last = dash == std::string_view::npos ? first : number(text.substr(dash + 1));
    if (first < 1 || last < first) {
        return std::nullopt;
    }
    return std::pair{first, last};
}

void parse_warn_off(const std::string &where, const std::vector<std::string> &tokens,
                    control_directive directive, control_file_result &result)
{
    std::string_view code_flag = tokens.front() == "lint_off" ? "-rule" : "-code";
    auto flags = read_flags(where, tokens, {code_flag, "-file", "-lines"}, result);
    if (!flags) {
        return;
    }
    if (!flags->contains(code_flag)) {
        result.errors.push_back(std::format("{}: '{}' needs {}", where, tokens.front(), code_flag));
        return;
    }
    directive.type = control_directive::kind::WARN_OFF;
    directive.name = value_of(*flags, code_flag);
    directive.file_glob = value_of(*flags, "-file");
    directive.line_range = value_of(*flags, "-lines");
    if (flags->contains("-lines") && !parse_lines(directive.line_range)) {
        result.errors.push_back(std::format("{}: -lines {}: expected a line or a range like 40-62",
                                            where, directive.line_range));
        return;
    }
    result.directives.push_back(std::move(directive));
}

void parse_directive(const std::string &path, int line_number,
                     const std::vector<std::string> &tokens, control_file_result &result)
{
    std::string where = std::format("{}:{}", path, line_number);
    control_directive directive;
    directive.line = line_number;
    const std::string &keyword = tokens.front();
    if (keyword == "set") {
        parse_set(where, tokens, std::move(directive), result);
    } else if (keyword == "warn_off" || keyword == "lint_off") {
        parse_warn_off(where, tokens, std::move(directive), result);
    } else {
        result.errors.push_back(
            std::format("{}: unknown control-file directive '{}'", where, keyword));
    }
}

// Adds a 'set' to the options, after checking it by itself so that a fault names its line.
void apply_set(const std::string &where, const control_directive &d, options &opts,
               std::vector<std::string> &errors)
{
    if (!d.unit.empty() || !d.file_glob.empty()) {
        errors.push_back(std::format("{}: 'set' with -unit or -file isn't supported yet; without "
                                     "them it applies to the whole run",
                                     where));
        return;
    }
    bool is_opt = d.type == control_directive::kind::SET_OPT;
    options alone = opts;
    alone.conv_options.clear();
    alone.style_options.clear();
    alone.style_preset.clear();
    (is_opt ? alone.conv_options : alone.style_options).push_back({d.name, d.value});
    std::vector<std::string> problems;
    static_cast<void>(resolve_options(alone, problems));
    for (const std::string &problem : problems) {
        errors.push_back(std::format("{}: {}", where, problem));
    }
    (is_opt ? opts.conv_options : opts.style_options).push_back({d.name, d.value});
}

} // namespace

control_file_result parse_control_file(const std::string &path)
{
    control_file_result result;
    std::ifstream stream(path);
    if (!stream) {
        result.errors.push_back(std::format("{}: cannot open control file", path));
        return result;
    }

    std::string line;
    int line_number = 0;
    while (std::getline(stream, line)) {
        ++line_number;
        std::vector<std::string> tokens;
        if (!tokenize_line(std::string(hb::common::without_bom(line)), tokens)) {
            result.errors.push_back(std::format("{}:{}: unterminated quote", path, line_number));
        } else if (!tokens.empty()) {
            parse_directive(path, line_number, tokens, result);
        }
    }
    return result;
}

std::vector<hb::common::suppression> apply_control_files(options &opts,
                                                         std::vector<std::string> &errors)
{
    std::vector<hb::common::suppression> off;
    for (const std::string &path : opts.control_files) {
        control_file_result file = parse_control_file(path);
        errors.insert(errors.end(), file.errors.begin(), file.errors.end());
        for (const control_directive &d : file.directives) {
            if (d.type != control_directive::kind::WARN_OFF) {
                apply_set(std::format("{}:{}", path, d.line), d, opts, errors);
                continue;
            }
            auto lines = parse_lines(d.line_range).value_or(std::pair{0, 0});
            off.push_back({d.name, d.file_glob, lines.first, lines.second});
        }
    }
    return off;
}

} // namespace hb::driver
