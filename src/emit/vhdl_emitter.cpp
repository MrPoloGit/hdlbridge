// vhdl_emitter.cpp - a module as an entity and an architecture.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_emitter.hpp"

#include <utility>
#include <algorithm>
#include <array>
#include <cctype>
#include <format>

#include "emit/vhdl_layout.hpp"
#include "emit/vhdl_writer.hpp"

namespace hb::emit
{

namespace
{

constexpr std::string_view rtl_name = "rtl";

bool starts_like_a_pragma(std::string_view text)
{
    std::size_t first = text.find_first_not_of(" \t");
    std::string_view rest =
        first == std::string_view::npos ? std::string_view{} : text.substr(first);
    return rest.starts_with("synthesis") || rest.starts_with("synopsys") ||
           rest.starts_with("pragma") || rest.starts_with("translate") || rest.starts_with("rtl_");
}

std::string comment_line(std::string_view text)
{
    return std::format("--{}{}", starts_like_a_pragma(text) ? " (verilog)" : "", text);
}

// The text of one helper function, by the key use_helper() was given.
// Its own names start 'hb_', so that none hides a signal or generic of the design.
std::string helper_text(std::string_view key, const std::string &pad)
{
    std::string head;
    std::string body;
    if (key == "hb_lsb") {
        head = "hb_lsb(hb_v : std_logic_vector) return std_logic";
        body = "return hb_v(hb_v'right);"; // a concatenation is indexed upwards
    } else if (key == "hb_amount") {
        head = "hb_amount(hb_v : unsigned) return natural";
        return std::format(
            "{0}function {1} is\n{0}{0}alias hb_x : unsigned(hb_v'length - 1 downto 0) is hb_v;"
            "\n{0}begin\n{0}{0}if hb_x(hb_x'high downto 30) /= 0 then\n"
            "{0}{0}{0}return 2 ** 30;\n{0}{0}end if;\n"
            "{0}{0}return to_integer(hb_x(29 downto 0));\n{0}end function;\n",
            pad, head);
    } else if (key == "hb_at_least_one") {
        head = "hb_at_least_one(hb_n : integer) return integer";
        body = "if hb_n < 1 then\n" + pad + pad + pad + "return 1;\n" + pad + pad + "end if;\n" +
               pad + pad + "return hb_n;";
    } else if (key.starts_with("subtype:")) {
        return std::format("{}subtype {};\n", pad, key.substr(key.find(':') + 1));
    } else if (key == "hb_fit") {
        head = "hb_fit(hb_v : signed; hb_n : natural) return signed";
        body = "if hb_n > hb_v'length then\n" + pad + pad + pad + "return resize(hb_v, hb_n);\n" +
               pad + pad + "end if;\n" + pad + pad + "return signed(resize(unsigned(hb_v), hb_n));";
    } else if (key == "hb_bit") {
        head = "hb_bit(hb_c : boolean) return std_logic";
        body = "if hb_c then\n" + pad + pad + pad + "return '1';\n" + pad + pad + "end if;\n" +
               pad + pad + "return '0';";
    } else if (key == "hb_and" || key == "hb_or" || key == "hb_xor") {
        head = std::format("{}(hb_v : std_logic_vector) return std_logic", key);
        return std::format(
            "{0}function {1} is\n{0}{0}variable hb_r : std_logic := '{2}';\n"
            "{0}begin\n{0}{0}for hb_i in hb_v'range loop\n{0}{0}{0}hb_r := hb_r {3} hb_v(hb_i);\n"
            "{0}{0}end loop;\n{0}{0}return hb_r;\n{0}end function;\n",
            pad, head, key == "hb_and" ? '1' : '0', key.substr(3));
    } else if (key == "hb_int_and" || key == "hb_int_or" || key == "hb_int_xor") {
        head = std::format("{}(hb_a, hb_b : integer) return integer", key);
        body = std::format("return to_integer(to_signed(hb_a, 32) {} to_signed(hb_b, 32));",
                           key.substr(key.rfind('_') + 1));
    } else if (key == "hb_int_shl") {
        head = "hb_int_shl(hb_a, hb_n : integer) return integer";
        body = "return to_integer(shift_left(to_signed(hb_a, 32), hb_n));";
    } else if (key == "hb_int_shr") {
        head = "hb_int_shr(hb_a, hb_n : integer) return integer";
        body = "return to_integer(signed(shift_right(unsigned(to_signed(hb_a, 32)), hb_n)));";
    } else if (key.starts_with("hb_part:")) {
        std::string_view type = key.substr(key.find(':') + 1);
        head = std::format("hb_part(hb_v : {0}; hb_low, hb_width : natural) return {0}", type);
        body = "return hb_v(hb_low + (hb_width - 1) downto hb_low);";
    } else if (key.starts_with("hb_repeat:")) {
        std::string_view type = key.substr(key.find(':') + 1);
        return std::format(
            "{0}function hb_repeat(hb_v : {1}; hb_n : integer) return {1} is\n"
            "{0}{0}alias hb_x : {1}(hb_v'length - 1 downto 0) is hb_v;\n"
            "{0}{0}variable hb_r : {1}(hb_n * hb_v'length - 1 downto 0);\n{0}begin\n"
            "{0}{0}for hb_i in 0 to hb_n - 1 loop\n"
            "{0}{0}{0}hb_r((hb_i + 1) * hb_v'length - 1 downto hb_i * hb_v'length) := hb_x;\n"
            "{0}{0}end loop;\n{0}{0}return hb_r;\n{0}end function;\n",
            pad, type);
    } else if (key.starts_with("hb_at:")) {
        std::string_view type = key.substr(key.find(':') + 1);
        return std::format("{0}function hb_at(hb_v : {1}; hb_n : natural) return std_logic is\n"
                           "{0}{0}alias hb_x : {1}(hb_v'length - 1 downto 0) is hb_v;\n{0}begin\n"
                           "{0}{0}return hb_x(hb_n);\n{0}end function;\n",
                           pad, type);
    } else if (key == "hb_clog2") {
        head = "hb_clog2(hb_n : integer) return integer";
        return std::format(
            "{0}function {1} is\n{0}{0}variable hb_bits : integer := 0;\n"
            "{0}{0}variable hb_left : integer := hb_n - 1;\n{0}begin\n"
            "{0}{0}while hb_left > 0 loop\n{0}{0}{0}hb_bits := hb_bits + 1;\n"
            "{0}{0}{0}hb_left := hb_left / 2;\n{0}{0}end loop;\n{0}{0}return hb_bits;\n"
            "{0}end function;\n",
            pad, head);
    } else { // hb_if:<type>
        std::string_view type = key.substr(key.find(':') + 1);
        head = std::format("hb_if(hb_c : boolean; hb_a, hb_b : {0}) return {0}", type);
        body = "if hb_c then\n" + pad + pad + pad + "return hb_a;\n" + pad + pad + "end if;\n" +
               pad + pad + "return hb_b;";
    }
    return std::format("{0}function {1} is\n{0}begin\n{0}{0}{2}\n{0}end function;\n", pad, head,
                       body);
}

// The reserved words this emitter writes. Sorted.
constexpr std::array<std::string_view, 54> keywords = {
    "all",      "and",     "architecture", "array",  "assert",    "begin",   "case",  "constant",
    "downto",   "else",    "elsif",        "end",    "entity",    "exit",    "for",   "function",
    "generate", "generic", "if",           "impure", "in",        "inout",   "is",    "library",
    "loop",     "map",     "mod",          "nand",   "nor",       "not",     "null",  "of",
    "or",       "others",  "out",          "port",   "procedure", "process", "range", "rem",
    "report",   "return",  "severity",     "signal", "then",      "to",      "type",  "use",
    "variable", "when",    "while",        "with",   "xnor",      "xor",
};

// '--style keyword-case=upper': outside comments, literals and extended identifiers.
std::string with_upper_keywords(const std::string &text)
{
    auto is_name = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    std::string out = text;
    std::size_t i = 0;
    while (i < out.size()) {
        char c = out[i];
        if (c == '-' && i + 1 < out.size() && out[i + 1] == '-') {
            i = std::min(out.find('\n', i), out.size());
        } else if (c == '"' || c == '\\') {
            std::size_t end = out.find(c, i + 1);
            i = end == std::string::npos ? out.size() : end + 1;
        } else if (c == '\'' && i + 2 < out.size() && out[i + 2] == '\'' &&
                   (i == 0 || (!is_name(out[i - 1]) && out[i - 1] != ')'))) {
            i += 3; // a character literal, not an attribute or a qualification
        } else if (is_name(c)) {
            std::size_t end = i;
            while (end < out.size() && is_name(out[end])) {
                ++end;
            }
            std::string_view word = std::string_view(out).substr(i, end - i);
            if (std::binary_search(keywords.begin(), keywords.end(), word)) {
                for (std::size_t at = i; at < end; ++at) {
                    out[at] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[at])));
                }
            }
            i = end;
        } else {
            ++i;
        }
    }
    return out;
}

} // namespace

rep rep_of(const hb::ir::type &type)
{
    if (type.width == 1 && !type.is_vector) {
        return rep::BIT;
    }
    if (type.is_signed) {
        return rep::SGN;
    }
    return type.is_numeric ? rep::UNS : rep::VEC;
}

std::string_view type_name(rep kind)
{
    switch (kind) {
    case rep::BIT:
        return "std_logic";
    case rep::VEC:
        return "std_logic_vector";
    case rep::UNS:
        return "unsigned";
    case rep::SGN:
        return "signed";
    }
    return "";
}

vhdl_writer::vhdl_writer(const hb::ir::module &module, const ir_modules &modules,
                         std::vector<name_mapping> *name_map, const style_options &style,
                         const hb::common::comment_table *comments)
    : module_(module), modules_(modules), style_(style), comments_(comments), names_(name_map)
{
}

std::string vhdl_writer::indent(int level) const
{
    // NOLINTNEXTLINE(modernize-return-braced-init-list): braces would make (count, char) a list
    return std::string(static_cast<std::size_t>(level * style_.indent_width), style_.indent_char);
}

bool vhdl_writer::is_blank_in_source(int line) const
{
    return line > 0 && !comments_->code.contains(line) && !comments_->own.contains(line) &&
           !comments_->trailing.contains(line);
}

// The comment lines right above `line`, and with 'blank-lines=keep' a blank line above those.
std::string vhdl_writer::lead(int line, int level)
{
    if (!comments_ || line <= 0) {
        return {};
    }
    int first = line;
    while (comments_->own.contains(first - 1) && !used_comments_.contains(first - 1)) {
        --first;
    }
    std::string out;
    if (style_.keep_blank_lines && is_blank_in_source(first - 1) && blanked_.insert(first).second) {
        out = "\n";
    }
    for (int at = first; at < line; ++at) {
        used_comments_.insert(at);
        if (style_.strip_comments) {
            continue;
        }
        const std::string &text = comments_->own.at(at);
        for (std::size_t from = 0; from <= text.size();) {
            std::size_t end = std::min(text.find('\n', from), text.size());
            out += indent(level) + comment_line(std::string_view(text).substr(from, end - from)) +
                   "\n";
            from = end + 1;
        }
    }
    return out;
}

// The comment after the code on 'line', the first time only: one line may give several.
std::string vhdl_writer::trail(int line)
{
    if (!comments_ || style_.strip_comments || !comments_->trailing.contains(line) ||
        !trailed_.insert(line).second) {
        return {};
    }
    std::string text = comments_->trailing.at(line);
    std::replace(text.begin(), text.end(), '\n', ' ');
    return " " + comment_line(text);
}

// '7 downto 0' with its type name; symbolic bounds are integer expressions.
std::string vhdl_writer::vector_type_text(const hb::ir::type &type, rep kind)
{
    if (kind == rep::BIT) {
        return "std_logic";
    }
    std::string high = type.width_hi_expr ? integer(*type.width_hi_expr)
                                          : std::to_string(type.low + type.width - 1);
    std::string low = type.width_lo_expr ? integer(*type.width_lo_expr) : std::to_string(type.low);
    return std::format("{}({} downto {})", type_name(kind), high, low);
}

std::string vhdl_writer::signal_type_text(const hb::ir::type &type)
{
    return vector_type_text(type, rep_of(type));
}

// Generics and ports take their names first, so every module sees the same ones.
void vhdl_writer::declare_interface()
{
    for (const hb::ir::generic &g : module_.generics) {
        names_.declare(g.name);
        signal_info info;
        info.kind = g.is_typed ? rep_of(g.kind) : rep::SGN;
        info.width = g.is_typed ? g.kind.width : 32;
        info.is_integer = !g.is_typed;
        signals_[g.name] = info;
    }
    for (const hb::ir::port &p : module_.ports) {
        names_.declare(p.name);
        signal_info info;
        info.kind = rep_of(p.kind);
        info.width = p.kind.width;
        info.low = p.kind.low;
        signals_[p.name] = info;
    }
    declare_constants(module_);
    for (const hb::ir::function &f : module_.functions) {
        names_.declare(f.name);
    }
    declare_signals(module_);
}

// The entity's port list. With 'ports=compact', neighbours alike in mode, type and starting
// value share a line, unless a comment belongs between them.
std::string vhdl_writer::ports_text()
{
    struct port_line {
        std::string lead;
        std::string names;
        std::string declared;
        std::string trail;
    };
    std::vector<port_line> lines;
    for (const hb::ir::port &p : module_.ports) {
        const char *mode = "inout";
        if (p.dir == hb::ir::port_dir::INPUT) {
            mode = "in";
        } else if (p.dir == hb::ir::port_dir::OUTPUT) {
            mode = "out";
        }
        std::string init = p.init ? " := " + value(*p.init, rep_of(p.kind)) : "";
        port_line next{lead(p.line, 2), names_.ref(p.name),
                       std::format("{} {}{}", mode, signal_type_text(p.kind), init), trail(p.line)};
        bool is_joined = style_.compact_ports && !lines.empty() && next.lead.empty() &&
                         next.trail.empty() && lines.back().trail.empty() &&
                         lines.back().declared == next.declared;
        if (is_joined) {
            lines.back().names += ", " + next.names;
        } else {
            lines.push_back(std::move(next));
        }
    }
    if (lines.empty()) {
        return {};
    }
    std::string out = indent(1) + "port (\n";
    for (std::size_t i = 0; i < lines.size(); ++i) {
        out += std::format("{}{}{} : {}{}{}\n", lines[i].lead, indent(2), lines[i].names,
                           lines[i].declared, i + 1 < lines.size() ? ";" : "", lines[i].trail);
    }
    return out + indent(1) + ");\n";
}

std::string vhdl_writer::entity_text()
{
    std::string name = vhdl_module_name(module_.name);
    std::string out = lead(module_.line, 0);
    out += std::format("entity {} is\n", name);
    if (!module_.generics.empty()) {
        out += indent(1) + "generic (\n";
        bool outer_static = std::exchange(is_static_, true);
        for (std::size_t i = 0; i < module_.generics.size(); ++i) {
            const hb::ir::generic &g = module_.generics[i];
            std::string type = g.is_typed ? signal_type_text(g.kind) : "integer";
            std::string init =
                g.is_typed ? value(*g.default_expr, rep_of(g.kind)) : integer(*g.default_expr);
            out += std::format("{}{}{} : {} := {}{}{}\n", lead(g.line, 2), indent(2),
                               names_.ref(g.name), type, init,
                               i + 1 < module_.generics.size() ? ";" : "", trail(g.line));
        }
        is_static_ = outer_static;
        out += indent(1) + ");\n";
    }
    out += ports_text();
    return out + "end entity;\n";
}

void vhdl_writer::declare_constants(const hb::ir::region &r)
{
    for (const hb::ir::localparam &c : r.localparams) {
        names_.declare(c.name);
        signal_info info;
        info.is_integer = c.kind.width == 0;
        info.kind = info.is_integer ? rep::SGN : rep_of(c.kind);
        info.width = info.is_integer ? 32 : c.kind.width;
        signals_[c.name] = info;
    }
}

std::string vhdl_writer::constant_declarations(std::span<const hb::ir::localparam> constants,
                                               int level)
{
    std::string out;
    bool outer_static = std::exchange(is_static_, true);
    for (const hb::ir::localparam &c : constants) {
        bool is_integer = c.kind.width == 0;
        std::string type = is_integer ? "integer" : signal_type_text(c.kind);
        std::string init = is_integer ? integer(*c.value) : value(*c.value, rep_of(c.kind));
        out += std::format("{}{}constant {} : {} := {};{}\n", lead(c.line, level), indent(level),
                           names_.ref(c.name), type, init, trail(c.line));
    }
    is_static_ = outer_static;
    return out;
}

std::string vhdl_writer::declarations()
{
    // A constant follows the functions its value calls, and a later function may read it.
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i <= module_.functions.size(); ++i) {
        std::size_t first = next;
        while (next < module_.localparams.size() &&
               (i == module_.functions.size() || module_.localparams[next].function_index <= i)) {
            ++next;
        }
        out += constant_declarations(module_.localparams.subspan(first, next - first), 1);
        if (i < module_.functions.size()) {
            out += function_text(module_.functions[i]);
        }
    }
    return out + signal_declarations(module_.signals, 1);
}

// Each element of a memory has a value or none, which VHDL writes as 'U'.
std::string vhdl_writer::initial_words(const hb::ir::signal &s)
{
    rep kind = rep_of(s.kind);
    std::string unset = kind == rep::BIT ? "'U'" : "(others => 'U')";
    std::vector<std::string> words;
    for (const hb::ir::expr *word : s.init_values) {
        words.push_back(word ? value(*word, kind) : unset);
    }
    if (std::all_of(words.begin(), words.end(),
                    [&](const std::string &w) { return w == words.front(); })) {
        return "(others => " + words.front() + ")";
    }
    std::string out = "(";
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (i % 8 == 0 && i != 0) {
            out += ",\n" + indent(2);
        } else if (i != 0) {
            out += ", ";
        }
        out += words[i];
    }
    return out + ")";
}

std::string vhdl_writer::signal_declarations(std::span<const hb::ir::signal> signals, int level)
{
    std::string out;
    for (const hb::ir::signal &s : signals) {
        std::string type;
        std::string init;
        if (s.kind.array_depth > 0) {
            type = names_.fresh(std::format("{}_t", s.name));
            std::string left = s.kind.array_left_expr ? integer(*s.kind.array_left_expr)
                                                      : std::to_string(s.kind.array_left);
            std::string right = s.kind.array_right_expr ? integer(*s.kind.array_right_expr)
                                                        : std::to_string(s.kind.array_right);
            out += std::format("{}type {} is array ({} {} {}) of {};\n", indent(level), type, left,
                               s.kind.array_descending ? "downto" : "to", right,
                               signal_type_text(s.kind));
            if (!s.init_values.empty()) {
                init = " := " + initial_words(s);
            }
        } else {
            type = signal_type_text(s.kind);
            if (!s.init_values.empty()) {
                init = " := " + value(*s.init_values[0], rep_of(s.kind));
            }
        }
        out += std::format("{}{}signal {} : {}{};{}\n", lead(s.line, level), indent(level),
                           names_.ref(s.name), type, init, trail(s.line));
    }
    return out;
}

std::string vhdl_writer::helpers() const
{
    std::string out;
    for (const std::string &key : helpers_) {
        out += helper_text(key, indent(1));
    }
    return out;
}

// What the entity calls has to be declared ahead of it, so it goes in a package of its own.
std::string vhdl_writer::helper_package(const std::set<std::string> &used,
                                        std::string_view name) const
{
    std::string specs;
    std::string bodies;
    for (const std::string &key : used) {
        std::string text = helper_text(key, indent(1));
        std::size_t body_at = text.find(" is\n");
        if (body_at == std::string::npos) { // a subtype: a declaration alone
            specs += text;
            continue;
        }
        specs += text.substr(0, body_at) + ";\n";
        bodies += text;
    }
    std::string out = std::format("package {} is\n{}end package;\n\n", name, specs);
    if (!bodies.empty()) {
        out += std::format("package body {} is\n{}end package body;\n\n", name, bodies);
    }
    return out;
}

// Ports of another VHDL type than the signal connected to them are converted in the map.
std::string vhdl_writer::instance_text(const hb::ir::instance &i, int level)
{
    const hb::ir::module &child = *modules_.at(i.module_name);
    vhdl_names child_names;
    for (const hb::ir::generic &g : child.generics) {
        child_names.declare(g.name);
    }
    std::string ports;
    for (std::size_t n = 0; n < i.ports.size(); ++n) {
        const hb::ir::connection &c = i.ports[n];
        const hb::ir::port &p = child.ports[n];
        std::string formal = child_names.declare(p.name);
        std::string actual = "open";
        if (c.actual) {
            rep inner = rep_of(p.kind);
            rep outer = natural(*c.actual, inner).kind;
            actual = names_.ref(c.actual->text);
            if (inner == rep::BIT && outer != rep::BIT) {
                actual += std::format("({})", signals_[c.actual->text].low);
            } else if (inner != rep::BIT && outer == rep::BIT) {
                formal += std::format("({})", p.kind.low);
            } else if (inner != outer && p.dir == hb::ir::port_dir::INOUT) {
                formal = std::format("{}({})", type_name(outer), formal); // converted both ways
                actual = std::format("{}({})", type_name(inner), actual);
            } else if (inner != outer && p.dir == hb::ir::port_dir::INPUT) {
                actual = std::format("{}({})", type_name(inner), actual);
            } else if (inner != outer) {
                formal = std::format("{}({})", type_name(outer), formal);
            }
        }
        std::string before = style_.compact_ports ? ", " : ",\n" + indent(level + 2);
        std::string first = style_.compact_ports ? "" : indent(level + 2);
        ports += std::format("{}{} => {}", n == 0 ? first : before, formal, actual);
    }
    std::string generics;
    bool outer_static = std::exchange(is_static_, true);
    for (const hb::ir::connection &g : i.generics) {
        auto declared = std::find_if(child.generics.begin(), child.generics.end(),
                                     [&](const hb::ir::generic &d) { return d.name == g.name; });
        std::string actual = declared != child.generics.end() && declared->is_typed
                                 ? value(*g.actual, rep_of(declared->kind))
                                 : integer(*g.actual);
        std::string before = style_.compact_ports ? ", " : ",\n" + indent(level + 2);
        std::string first = style_.compact_ports ? "" : indent(level + 2);
        generics += std::format("{}{} => {}", generics.empty() ? first : before,
                                child_names.ref(g.name), actual);
    }
    is_static_ = outer_static;
    std::string out = std::format("{}{}{} : entity work.{}", lead(i.line, level), indent(level),
                                  names_.declare(i.label), vhdl_module_name(i.module_name));
    auto add_map = [&](std::string_view kind, const std::string &items) {
        if (items.empty()) {
            return;
        }
        std::string pad = indent(level + 1);
        out += style_.compact_ports ? std::format("\n{}{} map ({})", pad, kind, items)
                                    : std::format("\n{0}{1} map (\n{2}\n{0})", pad, kind, items);
    };
    add_map("generic", generics);
    add_map("port", ports);
    return out + ";\n";
}

std::string vhdl_writer::write(std::string_view source_file)
{
    declare_interface();
    std::string name = vhdl_module_name(module_.name);
    std::string body;
    for (const hb::ir::expr *check : module_.elaboration_checks) {
        body += std::format("{}assert {}\n{}report \"{}: the parameters don't suit this "
                            "conversion\" severity failure;\n",
                            indent(1), integer_test(*check), indent(2), module_.name);
    }
    std::string entity;
    std::string copies;              // signals standing in for 'out' ports
    std::set<std::string> in_entity; // helpers the entity calls
    auto write_entity = [&] {
        std::set<std::string> in_body = std::exchange(helpers_, {});
        entity = entity_text();
        in_entity = std::exchange(helpers_, std::move(in_body));
        for (const std::string &key : in_entity) {
            helpers_.erase(key);
        }
    };
    std::vector<const hb::ir::port *> stood_in = stood_in_outputs();
    bool is_entity_first = style_.vhdl93 || !stood_in.empty();
    if (is_entity_first) {
        write_entity(); // before any name is redirected
    }
    std::string drivers = redirect_outputs(stood_in, copies);
    body += region_text(module_, 1) + drivers;
    if (!is_entity_first) {
        write_entity();
    }
    for (const std::string &key : in_entity) {
        helpers_.erase(key); // the package's, for the architecture too
    }
    std::string declared = declarations() + copies;

    std::string out = style_.header ? vhdl_header(source_file) : std::string{};
    std::string context =
        "library ieee;\nuse ieee.std_logic_1164.all;\nuse ieee.numeric_std.all;\n";
    if (!in_entity.empty()) {
        std::string package = vhdl_module_name(std::format("{}_helpers", module_.name));
        out += context + "\n" + helper_package(in_entity, package);
        context += std::format("use work.{}.all;\n", package);
    }
    out += context + "\n" + entity;
    out += std::format("\narchitecture {} of {} is\n", rtl_name, name);
    out += helpers() + declared;
    out += "begin\n" + body + "end architecture;\n";
    out = apply_layout(out, style_);
    if (style_.upper_keywords) {
        out = with_upper_keywords(out);
    }
    if (style_.crlf) {
        std::string windows;
        for (char c : out) {
            windows += c == '\n' ? "\r\n" : std::string(1, c);
        }
        return windows;
    }
    return out;
}

namespace
{

// Whether `region`, its generate blocks included, instantiates only modules in `modules`.
bool has_all_children(const hb::ir::region &region, const ir_modules &modules)
{
    bool is_listed = std::ranges::all_of(region.instances, [&](const hb::ir::instance &i) {
        return modules.contains(i.module_name);
    });
    return is_listed && std::ranges::all_of(region.generates, [&](const hb::ir::generate *g) {
               return std::ranges::all_of(g->arms, [&](const hb::ir::generate_arm &arm) {
                   return has_all_children(arm.body, modules);
               });
           });
}

} // namespace

void drop_incomplete(ir_modules &modules)
{
    bool is_dropping = true;
    while (is_dropping) {
        is_dropping = std::erase_if(modules, [&](const auto &entry) {
                          return !has_all_children(*entry.second, modules);
                      }) != 0;
    }
}

std::string vhdl_header(std::string_view source_file)
{
    return std::format("-- Generated by hdlbridge from {}\n\n", source_file);
}

std::string emit_vhdl(const hb::ir::module &module, std::string_view source_file,
                      const ir_modules &modules, std::vector<name_mapping> *name_map,
                      const style_options &style, const hb::common::comment_table *comments)
{
    return vhdl_writer(module, modules, name_map, style, comments).write(source_file);
}

} // namespace hb::emit
