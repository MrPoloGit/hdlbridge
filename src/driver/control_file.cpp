// control_file.cpp - .hbc control file parsing.
// SPDX-License-Identifier: Apache-2.0
#include "driver/control_file.hpp"

#include <cctype>
#include <format>
#include <fstream>
#include <optional>

#include "common/source_manager.hpp"

namespace hb::driver
{

namespace
{

std::vector<std::string> tokenize_line(const std::string &line)
{
    std::vector<std::string> tokens;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])) != 0) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        if (line[i] == '"') {
            std::size_t end = line.find('"', i + 1);
            std::size_t stop = end == std::string::npos ? line.size() : end;
            tokens.push_back(line.substr(i + 1, stop - i - 1));
            i = end == std::string::npos ? line.size() : end + 1;
        } else {
            std::size_t start = i;
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])) == 0) {
                ++i;
            }
            tokens.push_back(line.substr(start, i - start));
        }
    }
    return tokens;
}

std::optional<std::string> flag_value(const std::vector<std::string> &tokens, std::string_view flag)
{
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        if (tokens[i] == flag) {
            return tokens[i + 1];
        }
    }
    return std::nullopt;
}

void parse_set(const std::string &path, int line_number, const std::vector<std::string> &tokens,
               control_file_result &result)
{
    bool is_opt = flag_value(tokens, "-opt").has_value();
    bool is_style = flag_value(tokens, "-style").has_value();
    if (is_opt == is_style) {
        result.errors.push_back(
            std::format("{}:{}: 'set' needs exactly one of -opt or -style", path, line_number));
        return;
    }

    control_directive directive;
    directive.type = is_opt ? control_directive::kind::SET_OPT : control_directive::kind::SET_STYLE;
    // Safe: the check above guarantees exactly one of -opt/-style is present.
    directive.name = *flag_value(tokens, is_opt ? "-opt" : "-style"); // NOLINT

    auto value = flag_value(tokens, "-value");
    if (!value) {
        result.errors.push_back(std::format("{}:{}: 'set' needs -value", path, line_number));
        return;
    }
    directive.value = *value;

    if (auto unit = flag_value(tokens, "-unit")) {
        directive.unit = *unit;
    }
    if (auto file_glob = flag_value(tokens, "-file")) {
        directive.file_glob = *file_glob;
    }
    result.directives.push_back(std::move(directive));
}

void parse_warn_off(const std::string &path, int line_number, const std::string &keyword,
                    const std::vector<std::string> &tokens, control_file_result &result)
{
    std::string_view code_flag = keyword == "lint_off" ? "-rule" : "-code";
    auto code = flag_value(tokens, code_flag);
    if (!code) {
        result.errors.push_back(
            std::format("{}:{}: '{}' needs {}", path, line_number, keyword, code_flag));
        return;
    }

    control_directive directive;
    directive.type = control_directive::kind::WARN_OFF;
    directive.name = *code;
    if (auto file_glob = flag_value(tokens, "-file")) {
        directive.file_glob = *file_glob;
    }
    if (auto lines = flag_value(tokens, "-lines")) {
        directive.line_range = *lines;
    }
    result.directives.push_back(std::move(directive));
}

void parse_directive(const std::string &path, int line_number,
                     const std::vector<std::string> &tokens, control_file_result &result)
{
    const std::string &keyword = tokens.front();
    if (keyword == "set") {
        parse_set(path, line_number, tokens, result);
    } else if (keyword == "warn_off" || keyword == "lint_off") {
        parse_warn_off(path, line_number, keyword, tokens, result);
    } else {
        result.errors.push_back(
            std::format("{}:{}: unknown control-file directive '{}'", path, line_number, keyword));
    }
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
        std::vector<std::string> tokens = tokenize_line(std::string(hb::common::without_bom(line)));
        if (tokens.empty() || tokens.front().starts_with('#')) {
            continue;
        }
        parse_directive(path, line_number, tokens, result);
    }
    return result;
}

} // namespace hb::driver
