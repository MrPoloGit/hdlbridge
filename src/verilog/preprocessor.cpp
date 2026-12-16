// preprocessor.cpp - `define, `ifdef and `include.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/preprocessor.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>

namespace hb::verilog
{

namespace
{

constexpr int max_depth = 64;
constexpr std::size_t max_expanded_tokens = 1U << 20U; // macros can grow exponentially

bool is_ignored_directive(std::string_view name)
{
    return name == "resetall" || name == "celldefine" || name == "endcelldefine";
}

// Directives whose arguments run to the end of their line.
bool is_ignored_line(std::string_view name)
{
    return name == "timescale" || name == "line" || name == "pragma" ||
           name == "unconnected_drive" || name == "nounconnected_drive";
}

void skip_line(const std::vector<token> &in, std::size_t &i)
{
    int line = in[i].logical_line;
    while (in[i + 1].kind != token_kind::END && in[i + 1].logical_line == line) {
        ++i;
    }
}

} // namespace

preprocessor::preprocessor(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                           std::vector<std::string> include_dirs)
    : arena_(arena), diagnostics_(diagnostics), include_dirs_(std::move(include_dirs))
{
}

std::string_view preprocessor::keep(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    char *copy = arena_.allocate_bytes(text.size(), 1);
    std::memcpy(copy, text.data(), text.size());
    return {copy, text.size()};
}

void preprocessor::error(const token &at, std::string message)
{
    diagnostics_.report(hb::common::severity::ERROR, {std::string(at.file), at.line, at.column},
                        std::move(message));
}

void preprocessor::define(std::string_view name, std::string_view body)
{
    macro m;
    m.body = tokenize(keep(body), "<command line>", diagnostics_, nullptr);
    m.body.pop_back();
    macros_.insert_or_assign(std::string(name), std::move(m));
}

bool preprocessor::add_file(const std::string &path, hb::common::comment_table *comments,
                            std::vector<token> &out)
{
    hb::common::source_manager sources;
    auto id = sources.load(path);
    if (!id) {
        return false;
    }
    add_text(path, sources.text(*id), comments, out);
    return true;
}

void preprocessor::add_text(const std::string &path, std::string_view source,
                            hb::common::comment_table *comments, std::vector<token> &out)
{
    std::string_view text = keep(source);
    std::size_t open_before = conditions_.size();
    std::vector<token> in = tokenize(text, keep(path), diagnostics_, comments);
    process(in, out);
    if (conditions_.size() != open_before) {
        error(in.back(), "an `ifdef in this file has no `endif");
        conditions_.resize(open_before);
    }
}

void preprocessor::process(const std::vector<token> &in, std::vector<token> &out)
{
    for (std::size_t i = 0; i < in.size() && in[i].kind != token_kind::END; ++i) {
        if (in[i].kind == token_kind::DIRECTIVE) {
            directive(in, i, out);
        } else if (is_active()) {
            out.push_back(in[i]);
        }
    }
}

// Handles the directive at in[i], leaving `i` on the last token it used.
void preprocessor::directive(const std::vector<token> &in, std::size_t &i, std::vector<token> &out)
{
    std::string_view name = in[i].text;
    if (conditional(in, i) || !is_active()) {
        return;
    }
    if (name == "define") {
        define_macro(in, i);
    } else if (name == "undef") {
        if (in[i + 1].kind == token_kind::IDENTIFIER) {
            macros_.erase(std::string(in[++i].text));
        }
    } else if (name == "include") {
        include(in, i, out);
    } else if (name == "default_nettype") {
        token mark = in[i];
        mark.text = in[i + 1].text == "none" ? "nettype_none" : "nettype_wire";
        out.push_back(mark);
        skip_line(in, i);
    } else if (is_ignored_line(name)) {
        skip_line(in, i);
    } else if (!is_ignored_directive(name)) {
        expand(in, i, out);
    }
}

bool preprocessor::conditional(const std::vector<token> &in, std::size_t &i)
{
    std::string_view name = in[i].text;
    bool is_if = name == "ifdef" || name == "ifndef";
    if (!is_if && name != "elsif" && name != "else" && name != "endif") {
        return false;
    }
    bool is_defined = false;
    if (is_if || name == "elsif") {
        if (in[i + 1].kind != token_kind::IDENTIFIER) {
            error(in[i], std::format("`{} needs a macro name", name));
            return true;
        }
        is_defined = macros_.contains(in[++i].text);
    }
    if (is_if) {
        condition c;
        c.is_parent_active = is_active();
        c.is_active = c.is_parent_active && (is_defined == (name == "ifdef"));
        c.was_taken = c.is_active;
        conditions_.push_back(c);
        return true;
    }
    if (conditions_.empty()) {
        error(in[i], std::format("`{} without an `ifdef", name));
        return true;
    }
    condition &c = conditions_.back();
    if (name == "endif") {
        conditions_.pop_back();
        return true;
    }
    c.is_active = c.is_parent_active && !c.was_taken && (name == "else" || is_defined);
    c.was_taken = c.was_taken || c.is_active;
    return true;
}

void preprocessor::define_macro(const std::vector<token> &in, std::size_t &i)
{
    int line = in[i].logical_line;
    auto on_line = [&](std::size_t at) {
        return in[at].kind != token_kind::END && in[at].logical_line == line;
    };
    if (!on_line(i + 1) || in[i + 1].kind != token_kind::IDENTIFIER) {
        error(in[i], "`define needs a macro name");
        return;
    }
    std::string name(in[++i].text);
    macro m;
    if (on_line(i + 1) && in[i + 1].text == "(" && !in[i + 1].has_space_before) {
        define_parameters(in, i, m);
    }
    while (on_line(i + 1)) {
        m.body.push_back(in[++i]);
    }
    macros_.insert_or_assign(std::move(name), std::move(m));
}

// "(a, b = text)" after a macro's name, leaving `i` on the closing parenthesis.
void preprocessor::define_parameters(const std::vector<token> &in, std::size_t &i, macro &m)
{
    int line = in[i].logical_line;
    auto on_line = [&](std::size_t at) {
        return in[at].kind != token_kind::END && in[at].logical_line == line;
    };
    m.has_parameters = true;
    int depth = 0;
    bool in_default = false;
    for (++i; on_line(i + 1); ++i) {
        const token &t = in[i + 1];
        std::string_view text = t.kind == token_kind::PUNCT ? t.text : std::string_view{};
        if (depth == 0 && text == ")") {
            break;
        }
        depth += text == "(" || text == "[" || text == "{" ? 1 : 0;
        depth -= text == ")" || text == "]" || text == "}" ? 1 : 0;
        if (depth == 0 && text == ",") {
            in_default = false;
        } else if (in_default) {
            m.defaults.back().push_back(t);
        } else if (depth == 0 && text == "=" && !m.parameters.empty()) {
            in_default = true;
            m.has_default.back() = true;
        } else if (t.kind == token_kind::IDENTIFIER) {
            m.parameters.push_back(t.text);
            m.defaults.emplace_back();
            m.has_default.push_back(false);
        }
    }
    ++i;
}

// Fills in the arguments a use leaves out or leaves empty. False if one has no default.
bool preprocessor::bind_arguments(const macro &m, std::vector<std::vector<token>> &arguments)
{
    if (m.parameters.empty()) {
        return arguments.size() == 1;
    }
    if (arguments.size() > m.parameters.size()) {
        return false;
    }
    for (std::size_t k = 0; k < m.parameters.size(); ++k) {
        if (k >= arguments.size() && !m.has_default[k]) {
            return false;
        }
        if (k >= arguments.size()) {
            arguments.push_back(m.defaults[k]);
        } else if (arguments[k].empty() && m.has_default[k]) {
            arguments[k] = m.defaults[k];
        }
    }
    return true;
}

void preprocessor::include(const std::vector<token> &in, std::size_t &i, std::vector<token> &out)
{
    const token &at = in[i];
    if (in[i + 1].kind != token_kind::STRING) {
        error(at, "`include needs a file name in quotes");
        return;
    }
    std::string name(in[++i].text);
    std::filesystem::path beside = std::filesystem::path(std::string(at.file)).parent_path() / name;
    std::vector<std::string> candidates = {beside.string()};
    for (const std::string &dir : include_dirs_) {
        candidates.push_back((std::filesystem::path(dir) / name).string());
    }
    if (++depth_ > max_depth) {
        error(at, "`include nests too deeply; does a file include itself?");
        --depth_;
        return;
    }
    bool is_found = std::any_of(candidates.begin(), candidates.end(), [&](const std::string &path) {
        return std::filesystem::is_regular_file(path) && add_file(path, nullptr, out);
    });
    if (!is_found) {
        error(at, std::format("can't find '{}'; add its directory with -I", name));
    }
    --depth_;
}

// Reads "(a, b)" after a macro name; commas inside brackets don't separate arguments.
bool preprocessor::read_arguments(const std::vector<token> &in, std::size_t &i,
                                  std::vector<std::vector<token>> &arguments)
{
    if (i + 1 >= in.size() || in[i + 1].text != "(") {
        return false;
    }
    ++i;
    arguments.emplace_back();
    int depth = 0;
    for (++i; i < in.size() && in[i].kind != token_kind::END; ++i) {
        std::string_view text = in[i].kind == token_kind::PUNCT ? in[i].text : std::string_view{};
        if (depth == 0 && text == ")") {
            return true;
        }
        if (depth == 0 && text == ",") {
            arguments.emplace_back();
            continue;
        }
        depth += text == "(" || text == "[" || text == "{" ? 1 : 0;
        depth -= text == ")" || text == "]" || text == "}" ? 1 : 0;
        arguments.back().push_back(in[i]);
    }
    return false;
}

// '``' glues the tokens beside it into one name; `"..`" makes a string of what is between.
void preprocessor::join(std::vector<token> &body)
{
    auto is_mark = [](const token &t, std::string_view mark) {
        return t.kind == token_kind::DIRECTIVE && t.text == mark;
    };
    std::vector<token> out;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (is_mark(body[i], "`") && !out.empty() && i + 1 < body.size()) {
            token &left = out.back();
            left.text = keep(std::string(left.text) + std::string(body[++i].text));
        } else if (is_mark(body[i], "\"")) {
            token text = body[i];
            text.kind = token_kind::STRING;
            std::string made;
            for (++i; i < body.size() && !is_mark(body[i], "\""); ++i) {
                made += (made.empty() || !body[i].has_space_before ? "" : " ");
                made += body[i].text;
            }
            text.text = keep(made);
            out.push_back(text);
        } else {
            out.push_back(body[i]);
        }
    }
    body = std::move(out);
}

void preprocessor::expand(const std::vector<token> &in, std::size_t &i, std::vector<token> &out)
{
    const token use = in[i];
    auto found = macros_.find(use.text);
    if (found == macros_.end()) {
        error(use, std::format("`{} is not defined; define it with -D", use.text));
        return;
    }
    const macro m = found->second;
    std::vector<std::vector<token>> arguments;
    if (m.has_parameters && (!read_arguments(in, i, arguments) || !bind_arguments(m, arguments))) {
        error(use, std::format("`{} takes {} argument(s)", use.text, m.parameters.size()));
        return;
    }
    std::vector<token> body;
    for (const token &t : m.body) {
        auto parameter = std::find(m.parameters.begin(), m.parameters.end(), t.text);
        if (t.kind == token_kind::IDENTIFIER && parameter != m.parameters.end()) {
            const auto &actual =
                arguments[static_cast<std::size_t>(parameter - m.parameters.begin())];
            body.insert(body.end(), actual.begin(), actual.end());
        } else {
            body.push_back(t);
        }
    }
    join(body);
    // Expanded tokens are placed where the macro was used.
    for (token &t : body) {
        t.file = use.file;
        t.line = use.line;
        t.column = use.column;
        t.logical_line = use.logical_line;
    }
    token end;
    body.push_back(end);
    bool was_within = expanded_ <= max_expanded_tokens;
    expanded_ += body.size();
    if (expanded_ > max_expanded_tokens) {
        if (was_within) {
            error(use,
                  std::format("`{} and the macros around it expand to too much text", use.text));
        }
        return;
    }
    if (++depth_ > max_depth) {
        error(use, std::format("`{} expands into itself", use.text));
    } else {
        process(body, out);
    }
    --depth_;
}

} // namespace hb::verilog
