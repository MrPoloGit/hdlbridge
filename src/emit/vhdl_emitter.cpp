// vhdl_emitter.cpp - a module as an entity and an architecture.
// SPDX-License-Identifier: Apache-2.0
#include "emit/vhdl_emitter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>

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
std::string helper_text(std::string_view key, const std::string &pad)
{
    std::string head;
    std::string body;
    if (key == "hb_lsb") {
        head = "hb_lsb(v : std_logic_vector) return std_logic";
        body = "return v(v'right);"; // a concatenation is indexed upwards
    } else if (key == "hb_amount") {
        head = "hb_amount(v : unsigned) return natural";
        return std::format(
            "{0}function {1} is\n{0}{0}alias x : unsigned(v'length - 1 downto 0) is v;"
            "\n{0}begin\n{0}{0}if x(x'high downto 30) /= 0 then\n"
            "{0}{0}{0}return 2 ** 30;\n{0}{0}end if;\n"
            "{0}{0}return to_integer(x(29 downto 0));\n{0}end function;\n",
            pad, head);
    } else if (key == "hb_at_least_one") {
        head = "hb_at_least_one(n : integer) return integer";
        body = "if n < 1 then\n" + pad + pad + pad + "return 1;\n" + pad + pad + "end if;\n" + pad +
               pad + "return n;";
    } else if (key.starts_with("subtype:")) {
        return std::format("{}subtype {};\n", pad, key.substr(key.find(':') + 1));
    } else if (key == "hb_fit") {
        head = "hb_fit(v : signed; n : natural) return signed";
        body = "if n > v'length then\n" + pad + pad + pad + "return resize(v, n);\n" + pad + pad +
               "end if;\n" + pad + pad + "return signed(resize(unsigned(v), n));";
    } else if (key == "hb_bit") {
        head = "hb_bit(c : boolean) return std_logic";
        body = "if c then\n" + pad + pad + pad + "return '1';\n" + pad + pad + "end if;\n" + pad +
               pad + "return '0';";
    } else if (key == "hb_and" || key == "hb_or" || key == "hb_xor") {
        head = std::format("{}(v : std_logic_vector) return std_logic", key);
        return std::format("{0}function {1} is\n{0}{0}variable r : std_logic := '{2}';\n"
                           "{0}begin\n{0}{0}for i in v'range loop\n{0}{0}{0}r := r {3} v(i);\n"
                           "{0}{0}end loop;\n{0}{0}return r;\n{0}end function;\n",
                           pad, head, key == "hb_and" ? '1' : '0', key.substr(3));
    } else if (key == "hb_clog2") {
        head = "hb_clog2(n : integer) return integer";
        return std::format("{0}function {1} is\n{0}{0}variable bits : integer := 0;\n"
                           "{0}{0}variable left : integer := n - 1;\n{0}begin\n"
                           "{0}{0}while left > 0 loop\n{0}{0}{0}bits := bits + 1;\n"
                           "{0}{0}{0}left := left / 2;\n{0}{0}end loop;\n{0}{0}return bits;\n"
                           "{0}end function;\n",
                           pad, head);
    } else { // hb_if:<type>
        std::string_view type = key.substr(key.find(':') + 1);
        head = std::format("hb_if(c : boolean; a, b : {0}) return {0}", type);
        body = "if c then\n" + pad + pad + pad + "return a;\n" + pad + pad + "end if;\n" + pad +
               pad + "return b;";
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

// The comment lines right above `line`.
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
    for (int at = first; at < line; ++at) {
        used_comments_.insert(at);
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

std::string vhdl_writer::trail(int line) const
{
    if (!comments_ || !comments_->trailing.contains(line)) {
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

std::string vhdl_writer::entity_text()
{
    std::string name = vhdl_module_name(module_.name);
    std::string out = lead(module_.line, 0);
    out += std::format("entity {} is\n", name);
    if (!module_.generics.empty()) {
        out += indent(1) + "generic (\n";
        for (std::size_t i = 0; i < module_.generics.size(); ++i) {
            const hb::ir::generic &g = module_.generics[i];
            std::string type = g.is_typed ? signal_type_text(g.kind) : "integer";
            std::string init =
                g.is_typed ? value(*g.default_expr, rep_of(g.kind)) : integer(*g.default_expr);
            out += std::format("{}{}{} : {} := {}{}{}\n", lead(g.line, 2), indent(2),
                               names_.ref(g.name), type, init,
                               i + 1 < module_.generics.size() ? ";" : "", trail(g.line));
        }
        out += indent(1) + ");\n";
    }
    if (!module_.ports.empty()) {
        out += indent(1) + "port (\n";
        for (std::size_t i = 0; i < module_.ports.size(); ++i) {
            const hb::ir::port &p = module_.ports[i];
            const char *mode = "inout";
            if (p.dir == hb::ir::port_dir::INPUT) {
                mode = "in";
            } else if (p.dir == hb::ir::port_dir::OUTPUT) {
                mode = "out";
            }
            std::string init = p.init ? " := " + value(*p.init, rep_of(p.kind)) : "";
            out += std::format("{}{}{} : {} {}{}{}{}\n", lead(p.line, 2), indent(2),
                               names_.ref(p.name), mode, signal_type_text(p.kind), init,
                               i + 1 < module_.ports.size() ? ";" : "", trail(p.line));
        }
        out += indent(1) + ");\n";
    }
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
    for (const hb::ir::localparam &c : constants) {
        bool is_integer = c.kind.width == 0;
        std::string type = is_integer ? "integer" : signal_type_text(c.kind);
        std::string init = is_integer ? integer(*c.value) : value(*c.value, rep_of(c.kind));
        out += std::format("{}{}constant {} : {} := {};{}\n", lead(c.line, level), indent(level),
                           names_.ref(c.name), type, init, trail(c.line));
    }
    return out;
}

std::string vhdl_writer::declarations()
{
    std::string out = constant_declarations(module_.localparams, 1);
    for (const hb::ir::function &f : module_.functions) {
        out += function_text(f);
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
        ports +=
            std::format("{}{}{} => {}", n == 0 ? "" : ",\n", indent(level + 2), formal, actual);
    }
    std::string generics;
    for (const hb::ir::connection &g : i.generics) {
        auto declared = std::find_if(child.generics.begin(), child.generics.end(),
                                     [&](const hb::ir::generic &d) { return d.name == g.name; });
        std::string actual = declared != child.generics.end() && declared->is_typed
                                 ? value(*g.actual, rep_of(declared->kind))
                                 : integer(*g.actual);
        generics += std::format("{}{}{} => {}", generics.empty() ? "" : ",\n", indent(level + 2),
                                child_names.ref(g.name), actual);
    }
    std::string out = std::format("{}{}{} : entity work.{}", lead(i.line, level), indent(level),
                                  names_.declare(i.label), vhdl_module_name(i.module_name));
    if (!generics.empty()) {
        out += std::format("\n{0}generic map (\n{1}\n{0})", indent(level + 1), generics);
    }
    if (!ports.empty()) {
        out += std::format("\n{0}port map (\n{1}\n{0})", indent(level + 1), ports);
    }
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
    std::string copies; // signals standing in for 'out' ports
    std::string drivers;
    if (style_.vhdl93) {
        entity = entity_text(); // before any name is redirected
        drivers = redirect_read_outputs(copies);
    }
    body += region_text(module_, 1) + drivers;
    if (!style_.vhdl93) {
        entity = entity_text();
    }
    std::string declared = declarations() + copies;

    std::string out = std::format("-- Generated by hdlbridge from {}\n\n", source_file);
    out += "library ieee;\nuse ieee.std_logic_1164.all;\nuse ieee.numeric_std.all;\n\n";
    out += entity;
    out += std::format("\narchitecture {} of {} is\n", rtl_name, name);
    out += helpers() + declared;
    out += "begin\n" + body + "end architecture;\n";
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

std::string emit_vhdl(const hb::ir::module &module, std::string_view source_file,
                      const ir_modules &modules, std::vector<name_mapping> *name_map,
                      const style_options &style, const hb::common::comment_table *comments)
{
    return vhdl_writer(module, modules, name_map, style, comments).write(source_file);
}

} // namespace hb::emit
