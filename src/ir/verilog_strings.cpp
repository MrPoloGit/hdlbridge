// verilog_strings.cpp - VHDL strings in messages, which Verilog has no type for.
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cctype>
#include <format>

#include "common/arena.hpp"
#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"
#include "ir/walk.hpp"

namespace hb::ir
{

namespace
{

// Deeper than any real nest of selections; a recursive function stops here.
constexpr int max_selections = 16;

// Whether a condition compares strings, which a Verilog vector wouldn't do as VHDL does.
bool has_string_literal(const expr &e)
{
    bool found = e.kind == expr_kind::STRING_CONST;
    for_each_child(e, [&](const expr &child) { found = found || has_string_literal(child); });
    return found;
}

} // namespace

// `e` with each of a function's parameters replaced by what the call passes for it.
expr *verilog_lowerer::with_arguments(const expr &e, const function &f, std::span<expr *const> args)
{
    if (e.kind == expr_kind::NAME) {
        for (std::size_t i = 0; i < f.params.size(); ++i) {
            if (common::to_lower(f.params[i].name) == common::to_lower(e.text)) {
                return args[i];
            }
        }
    }
    expr *out = copy_with_children(e);
    for (expr **child : {&out->a, &out->b, &out->c}) {
        *child = *child ? with_arguments(**child, f, args) : nullptr;
    }
    std::vector<expr *> items;
    for (const expr *item : e.args) {
        items.push_back(with_arguments(*item, f, args));
    }
    out->args = hb::common::make_array<expr *>(arena_, items);
    return out;
}

// What a function's body returns, as one '?:' over its conditions. Null if it does anything but
// choose and return.
expr *verilog_lowerer::returned_text(std::span<stmt *const> body, const function &f,
                                     std::span<expr *const> args, int depth)
{
    if (body.empty()) {
        return nullptr;
    }
    const stmt &first = *body.front();
    if (first.kind == stmt_kind::RETURN_STMT) {
        return selected_text(*with_arguments(*first.value, f, args), depth);
    }
    if (first.kind != stmt_kind::IF_STMT) {
        return nullptr;
    }
    // Without an 'else', what follows the 'if' is its 'else'.
    bool has_else = !first.branches.back().condition;
    expr *out =
        returned_text(has_else ? first.branches.back().body : body.subspan(1), f, args, depth);
    for (std::size_t i = first.branches.size() - (has_else ? 1 : 0); out && i-- > 0;) {
        expr *condition = with_arguments(*first.branches[i].condition, f, args);
        expr *chosen = returned_text(first.branches[i].body, f, args, depth);
        if (!chosen || has_string_literal(*condition)) {
            return nullptr;
        }
        expr *node = make(expr_kind::COND);
        node->a = condition;
        node->b = chosen;
        node->c = out;
        out = node;
    }
    return out;
}

// A string expression made of literals and conditions alone: a literal, a '?:', or a call of a
// function that only chooses among such. Null for anything else.
expr *verilog_lowerer::selected_text(const expr &e, int depth)
{
    if (e.kind == expr_kind::STRING_CONST) {
        return copy_with_children(e);
    }
    if (e.kind == expr_kind::COND) {
        expr *first = selected_text(*e.b, depth);
        expr *second = selected_text(*e.c, depth);
        if (!first || !second || has_string_literal(*e.a)) {
            return nullptr;
        }
        expr *node = copy_with_children(e);
        node->b = first;
        node->c = second;
        return node;
    }
    if (e.kind != expr_kind::CALL || depth >= max_selections) {
        return nullptr;
    }
    for (const function &f : m_.functions) {
        if (common::to_lower(f.name) == common::to_lower(e.text) && f.return_type.is_string &&
            f.locals.empty() && f.params.size() == e.args.size()) {
            return returned_text(f.body, f, e.args, depth + 1);
        }
    }
    return nullptr;
}

// Names of the string functions a message calls, in the order met.
void verilog_lowerer::string_calls(const expr *e, std::vector<std::string_view> &names) const
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::CALL && string_functions_.contains(common::to_lower(e->text))) {
        names.push_back(e->text);
    }
    for_each_child(*e, [&](const expr &child) { string_calls(&child, names); });
}

// Verilog has no strings. A piece that only picks among literals is written as that '?:' and
// printed with '%0s'; any other is cut from the message (format spec and argument), with a warning.
void verilog_lowerer::strip_string_message(stmt &s)
{
    std::string format(s.assert_message);
    std::string out;
    std::vector<expr *> kept;
    std::vector<std::string_view> names;
    std::size_t arg = 0;
    std::size_t cut = 0;
    bool is_changed = false;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%') {
            out += format[i];
            continue;
        }
        std::size_t end = i + 1;
        while (end < format.size() && std::isdigit(static_cast<unsigned char>(format[end]))) {
            ++end;
        }
        end = std::min(end, format.size() - 1);
        std::string spec = format.substr(i, end - i + 1);
        i = end;
        if (spec == "%%") {
            out += spec;
            continue;
        }
        expr *piece = arg < s.assert_args.size() ? s.assert_args[arg++] : nullptr;
        std::size_t before = names.size();
        string_calls(piece, names);
        if (names.size() != before) {
            if (expr *text = selected_text(*piece, 0)) {
                names.resize(before);
                out += "%0s"; // no leading zeros for the shorter of two literals
                kept.push_back(text);
                is_changed = true;
            } else {
                ++cut;
            }
            continue;
        }
        out += spec;
        kept.push_back(piece);
    }
    if (cut == 0 && !is_changed) {
        return;
    }
    s.assert_message = store(out);
    s.assert_args = hb::common::make_array<expr *>(arena_, kept);
    if (cut == 0) {
        return;
    }
    std::vector<std::string_view> distinct;
    for (std::string_view name : names) {
        if (std::find(distinct.begin(), distinct.end(), name) == distinct.end()) {
            distinct.push_back(name);
        }
    }
    std::string list;
    for (std::string_view name : distinct) {
        list += (list.empty() ? "" : ", ") + std::string(name);
    }
    warnings_.push_back({s.line, std::format("{} piece(s) of this assertion's message are built by "
                                             "VHDL string function(s) {}, which Verilog cannot "
                                             "write: left out of the message",
                                             cut, list)});
}

void verilog_lowerer::strip_string_messages(std::span<stmt *> body)
{
    for (stmt *s : body) {
        if (s->kind == stmt_kind::ASSERT_STMT) {
            strip_string_message(*s);
        }
        for (if_branch &b : s->branches) {
            strip_string_messages(b.body);
        }
        for (case_choice &c : s->cases) {
            strip_string_messages(c.body);
        }
        strip_string_messages(s->body);
    }
}

void verilog_lowerer::strip_string_messages(region &r)
{
    for (function &f : r.functions) {
        strip_string_messages(f.body);
    }
    for (process &p : r.processes) {
        strip_string_messages(p.body);
    }
    for (generate *g : r.generates) {
        for (generate_arm &arm : g->arms) {
            strip_string_messages(arm.body);
        }
    }
}

} // namespace hb::ir
