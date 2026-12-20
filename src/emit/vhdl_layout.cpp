// vhdl_layout.cpp - end labels, alignment, blank lines and line wrapping of finished VHDL.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_layout.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <vector>

namespace hb::emit
{

namespace
{

using line_list = std::vector<std::string>;

bool is_name_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }

// Past the literal or extended identifier that starts at `i`; `i` itself if none does.
std::size_t past_literal(std::string_view line, std::size_t i)
{
    // A tick after a name or ')' is an attribute or a qualification, not a character.
    bool is_character = line[i] == '\'' && i + 2 < line.size() && line[i + 2] == '\'' &&
                        (i == 0 || (!is_name_char(line[i - 1]) && line[i - 1] != ')'));
    if (is_character) {
        return i + 3;
    }
    if (line[i] != '"' && line[i] != '\\') {
        return i;
    }
    std::size_t end = line.find(line[i], i + 1);
    return end == std::string_view::npos ? line.size() : end + 1;
}

// Where the line's comment starts, or its length.
std::size_t comment_start(std::string_view line)
{
    for (std::size_t i = 0; i < line.size();) {
        if (line.substr(i).starts_with("--")) {
            return i;
        }
        i = std::max(past_literal(line, i), i + 1);
    }
    return line.size();
}

std::string_view trimmed(std::string_view text)
{
    std::size_t first = text.find_first_not_of(" \t");
    std::size_t last = text.find_last_not_of(" \t");
    return first == std::string_view::npos ? std::string_view{}
                                           : text.substr(first, last - first + 1);
}

// The line's code, without indentation or comment.
std::string_view code_of(std::string_view line)
{
    return trimmed(line.substr(0, comment_start(line)));
}

line_list split(const std::string &text)
{
    line_list lines;
    for (std::size_t from = 0; from < text.size();) {
        std::size_t end = std::min(text.find('\n', from), text.size());
        lines.push_back(text.substr(from, end - from));
        from = end + 1;
    }
    return lines;
}

std::string_view first_word(std::string_view text)
{
    return text.substr(0, text.find_first_of(" (;"));
}

// 'end entity;' becomes 'end entity name;', and so on for what else has a name.
void add_end_labels(line_list &lines)
{
    std::map<std::string, std::string, std::less<>> names; // by kind; only generates nest
    std::vector<std::string> generates;
    for (std::string &line : lines) {
        std::string_view code = code_of(line);
        if (code == "end generate;") {
            if (!generates.empty()) {
                line.insert(line.rfind(';'), " " + generates.back());
                generates.pop_back();
            }
            continue;
        }
        if (code.starts_with("end ") && code.ends_with(';')) {
            auto found = names.find(code.substr(4, code.size() - 5));
            if (found != names.end()) {
                line.insert(line.rfind(';'), " " + found->second);
            }
            continue;
        }
        std::size_t label = code.find(" : ");
        if (code.ends_with(" generate") && label != std::string_view::npos) {
            generates.emplace_back(code.substr(0, label));
            continue;
        }
        if (code.starts_with("impure ")) {
            code.remove_prefix(7);
        }
        for (std::string_view kind :
             {"entity", "architecture", "function", "procedure", "package body", "package"}) {
            if (code.starts_with(std::string(kind) + " ")) {
                names[std::string(kind)] = first_word(code.substr(kind.size() + 1));
                break;
            }
        }
    }
}

// A line 'alignment' can act on: what comes before the separator, and from it on.
struct aligned_line {
    std::size_t index;
    std::size_t key_end; // where the padding goes
};

void pad_run(line_list &lines, std::vector<aligned_line> &run)
{
    std::size_t widest = 0;
    for (const aligned_line &a : run) {
        widest = std::max(widest, a.key_end);
    }
    for (const aligned_line &a : run) {
        lines[a.index].insert(a.key_end, widest - a.key_end, ' ');
    }
    run.clear();
}

// The port mode written at `from`, or nothing: a generic has none.
std::string_view mode_at(std::string_view line, std::size_t from)
{
    std::string_view rest = line.substr(from);
    for (std::string_view mode : {"in ", "out ", "inout "}) {
        if (rest.starts_with(mode)) {
            return mode.substr(0, mode.size() - 1);
        }
    }
    return {};
}

// Makes the modes of one run of ports as wide as the longest among them.
void pad_modes(line_list &lines, const std::vector<aligned_line> &run)
{
    std::size_t widest = 0;
    for (const aligned_line &a : run) {
        widest = std::max(widest, mode_at(lines[a.index], a.key_end + 3).size());
    }
    for (const aligned_line &a : run) {
        std::size_t length = mode_at(lines[a.index], a.key_end + 3).size();
        if (length > 0) {
            lines[a.index].insert(a.key_end + 3 + length, widest - length, ' ');
        }
    }
}

// Lines up ':' in declarations and interfaces, port modes too, and '=>' in maps.
void align_columns(line_list &lines)
{
    std::vector<aligned_line> run;
    bool is_interface = false;
    bool is_map = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        std::string_view code = code_of(lines[i]);
        if (code.empty() && !trimmed(lines[i]).empty()) {
            continue; // a comment alone doesn't end a run
        }
        std::size_t at = std::string::npos;
        bool is_declaration = code.starts_with("signal ") || code.starts_with("constant ") ||
                              code.starts_with("variable ");
        if (is_map) {
            at = lines[i].find(" => ");
        } else if (is_interface || is_declaration) {
            at = lines[i].find(" : ");
        }
        if (at == std::string::npos) {
            if (is_interface) {
                pad_modes(lines, run);
            }
            pad_run(lines, run);
        } else {
            run.push_back({i, at});
        }
        if (code == "generic (" || code == "port (") {
            is_interface = true;
        } else if (code.ends_with("map (")) {
            is_map = true;
        } else if (code == ");" || code == ")") {
            is_interface = false;
            is_map = false;
        }
    }
    pad_run(lines, run);
}

// One blank line at most, and none right inside a parenthesis: 'blank-lines=keep' adds them
// where the source had one, which the emitter's own layout may already have done.
void tidy_blank_lines(line_list &lines)
{
    line_list out;
    for (std::string &line : lines) {
        bool is_blank = line.empty();
        if (is_blank && !out.empty() &&
            (out.back().empty() || code_of(out.back()).ends_with('('))) {
            continue;
        }
        out.push_back(std::move(line));
    }
    lines = std::move(out);
}

std::size_t width_of(std::string_view text, int tab_width)
{
    auto tabs = static_cast<std::size_t>(std::ranges::count(text, '\t'));
    return text.size() + tabs * static_cast<std::size_t>(tab_width - 1);
}

// Where to break a line of `limit` columns: the last space outside the most parentheses, if that
// leaves the line a third full, else the last one that fits, else the first after it.
std::size_t break_point(std::string_view code, std::size_t from, const style_options &style)
{
    auto limit = static_cast<std::size_t>(style.line_width);
    std::size_t last = std::string_view::npos;
    std::size_t outer = std::string_view::npos;
    int outer_depth = 0;
    int depth = 0;
    for (std::size_t i = from; i < code.size();) {
        if (code[i] == ' ') {
            std::size_t width = width_of(code.substr(0, i), style.indent_width);
            if (width > limit) {
                last = last == std::string_view::npos ? i : last;
                break;
            }
            last = i;
            bool is_far = width >= limit / 3;
            if (is_far && (outer == std::string_view::npos || depth <= outer_depth)) {
                outer = i;
                outer_depth = depth;
            }
        }
        depth += static_cast<int>(code[i] == '(') - static_cast<int>(code[i] == ')');
        i = std::max(past_literal(code, i), i + 1);
    }
    return outer != std::string_view::npos ? outer : last;
}

// VHDL breaks anywhere between words; the rest of a line is indented one level more.
void wrap_line(const std::string &line, const style_options &style, line_list &out)
{
    auto limit = static_cast<std::size_t>(style.line_width);
    std::size_t comment = comment_start(line);
    std::string code = line.substr(0, comment);
    code.resize(code.find_last_not_of(' ') + 1);
    std::string tail = comment < line.size() ? " " + line.substr(comment) : std::string{};
    std::size_t indent = code.find_first_not_of(" \t");
    if (indent == std::string::npos || width_of(code, style.indent_width) <= limit) {
        out.push_back(line);
        return;
    }
    std::string more = code.substr(0, indent) +
                       std::string(static_cast<std::size_t>(style.indent_width), style.indent_char);
    while (width_of(code, style.indent_width) > limit) {
        std::size_t start = code.find_first_not_of(" \t");
        std::size_t at = break_point(code, start, style);
        if (at == std::string_view::npos) {
            break;
        }
        std::string rest = more + code.substr(code.find_first_not_of(' ', at));
        if (rest.size() >= code.size()) {
            break; // nothing would be gained
        }
        out.push_back(code.substr(0, code.find_last_not_of(' ', at) + 1));
        code = std::move(rest);
    }
    out.push_back(code + tail);
}

} // namespace

std::string apply_layout(const std::string &text, const style_options &style)
{
    if (!style.end_labels && !style.align && !style.keep_blank_lines && style.line_width == 0) {
        return text;
    }
    line_list lines = split(text);
    if (style.end_labels) {
        add_end_labels(lines);
    }
    if (style.align) {
        align_columns(lines);
    }
    if (style.keep_blank_lines) {
        tidy_blank_lines(lines);
    }
    std::string out;
    for (const std::string &line : lines) {
        line_list pieces;
        if (style.line_width > 0) {
            wrap_line(line, style, pieces);
        } else {
            pieces.push_back(line);
        }
        for (const std::string &piece : pieces) {
            out += piece + "\n";
        }
    }
    return out;
}

} // namespace hb::emit
