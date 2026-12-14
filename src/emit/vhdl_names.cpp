// vhdl_names.cpp - VHDL identifiers.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_names.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace hb::emit
{

namespace
{

// VHDL-2008 reserved words, then the library names the output relies on. Sorted.
constexpr std::array<std::string_view, 143> reserved = {
    "abs",
    "access",
    "after",
    "alias",
    "all",
    "and",
    "architecture",
    "array",
    "assert",
    "assume",
    "attribute",
    "begin",
    "bit",
    "bit_vector",
    "block",
    "body",
    "boolean",
    "buffer",
    "bus",
    "case",
    "component",
    "configuration",
    "constant",
    "context",
    "cover",
    "default",
    "disconnect",
    "downto",
    "else",
    "elsif",
    "end",
    "entity",
    "exit",
    "fairness",
    "falling_edge",
    "false",
    "file",
    "for",
    "force",
    "function",
    "generate",
    "generic",
    "group",
    "guarded",
    "ieee",
    "if",
    "impure",
    "in",
    "inertial",
    "inout",
    "integer",
    "is",
    "label",
    "library",
    "linkage",
    "literal",
    "loop",
    "map",
    "mod",
    "nand",
    "natural",
    "new",
    "next",
    "nor",
    "not",
    "null",
    "numeric_std",
    "of",
    "on",
    "open",
    "or",
    "others",
    "out",
    "package",
    "parameter",
    "port",
    "positive",
    "postponed",
    "procedure",
    "process",
    "property",
    "protected",
    "pure",
    "range",
    "record",
    "register",
    "reject",
    "release",
    "rem",
    "report",
    "resize",
    "restrict",
    "return",
    "rising_edge",
    "rol",
    "ror",
    "select",
    "sequence",
    "severity",
    "shared",
    "shift_left",
    "shift_right",
    "signal",
    "signed",
    "sla",
    "sll",
    "sra",
    "srl",
    "std",
    "std_logic",
    "std_logic_1164",
    "std_logic_vector",
    "std_match",
    "strong",
    "subtype",
    "then",
    "to",
    "to_integer",
    "to_signed",
    "to_unsigned",
    "transport",
    "true",
    "type",
    "unaffected",
    "units",
    "unsigned",
    "until",
    "use",
    "variable",
    "vmode",
    "vprop",
    "vunit",
    "wait",
    "when",
    "while",
    "with",
    "work",
    "xnor",
    "xor",
    "std_ulogic",
    "std_ulogic_vector",
    "string",
    "time",
};

std::string folded(std::string_view text)
{
    std::string out(text);
    for (char &c : out) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
}

// Letters, digits and single underscores, starting with a letter and not ending in '_'.
bool is_basic(std::string_view name)
{
    auto is_letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    if (name.empty() || !is_letter(name.front()) || name.back() == '_' ||
        name.find("__") != std::string_view::npos) {
        return false;
    }
    bool has_only_name_characters = std::all_of(name.begin(), name.end(), [&](char c) {
        return is_letter(c) || (c >= '0' && c <= '9') || c == '_';
    });
    return has_only_name_characters &&
           std::find(reserved.begin(), reserved.end(), folded(name)) == reserved.end();
}

// A legal basic identifier made from `text`: for names the output invents itself.
std::string cleaned(std::string_view text)
{
    std::string out;
    for (char c : text) {
        bool is_kept = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (is_kept) {
            out += c;
        } else if (!out.empty() && out.back() != '_') {
            out += '_';
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    bool starts_with_letter = !out.empty() && !(out.front() >= '0' && out.front() <= '9');
    return starts_with_letter ? out : "n_" + out;
}

std::string extended(std::string_view name)
{
    std::string out = "\\";
    for (char c : name) {
        out += c == '\\' ? "\\\\" : std::string(1, c);
    }
    return out + "\\";
}

} // namespace

bool vhdl_names::claim(std::string_view basic_name)
{
    return taken_.insert(folded(basic_name)).second;
}

const std::string &vhdl_names::declare(std::string_view name)
{
    auto found = names_.find(name);
    if (found != names_.end()) {
        return found->second;
    }
    std::string out = is_basic(name) && claim(name) ? std::string(name) : extended(name);
    if (out != name && name_map_) {
        name_map_->push_back({std::string(name), out});
    }
    return names_.emplace(std::string(name), std::move(out)).first->second;
}

const std::string &vhdl_names::ref(std::string_view name) { return declare(name); }

void vhdl_names::redirect(std::string_view name, std::string_view to)
{
    names_.insert_or_assign(std::string(name), std::string(to));
}

std::string vhdl_names::fresh(std::string_view base)
{
    std::string start = cleaned(base);
    std::string name = start;
    for (int i = 2; !is_basic(name) || !claim(name); ++i) {
        name = std::format("{}_{}", start, i);
    }
    return name;
}

std::string vhdl_module_name(std::string_view name)
{
    return is_basic(name) ? std::string(name) : extended(name);
}

} // namespace hb::emit
