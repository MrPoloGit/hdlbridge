// lower_initial.cpp - 'initial' blocks and $readmemh: the values signals start with.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>

#include "common/case.hpp"
#include "common/source_manager.hpp"
#include "verilog/loop.hpp"

namespace hb::verilog
{

namespace
{

constexpr long long max_words = 1 << 20;

// The next word of a $readmem file; comments and '_' are dropped. Empty at the end.
std::string next_word(std::string_view text, std::size_t &pos)
{
    std::string word;
    while (pos < text.size()) {
        char c = text[pos];
        bool is_comment =
            c == '/' && pos + 1 < text.size() && (text[pos + 1] == '/' || text[pos + 1] == '*');
        if (is_comment) {
            bool is_line = text[pos + 1] == '/';
            std::size_t end = text.find(is_line ? "\n" : "*/", pos + 2);
            pos = end == std::string_view::npos ? text.size() : end + (is_line ? 1 : 2);
        } else if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++pos;
        } else {
            while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])) == 0 &&
                   text[pos] != '/') {
                if (text[pos] != '_') {
                    word += text[pos];
                }
                ++pos;
            }
            return word;
        }
        if (!word.empty()) {
            break;
        }
    }
    return word;
}

// The bits of a hexadecimal or binary word at `width` bits; "" if it isn't one or doesn't fit.
std::string word_bits(const std::string &word, unsigned digit_width, std::size_t width)
{
    std::string bits;
    for (char c : word) {
        char lower = hb::common::to_lower(c);
        if (lower == 'x' || lower == 'z') {
            bits.append(digit_width, lower);
            continue;
        }
        unsigned value = 16U;
        if (lower >= '0' && lower <= '9') {
            value = static_cast<unsigned>(lower - '0');
        } else if (lower >= 'a' && lower <= 'f') {
            value = static_cast<unsigned>(lower - 'a') + 10U;
        }
        if (value >= (1U << digit_width)) {
            return {};
        }
        for (unsigned i = digit_width; i-- > 0;) {
            bits += ((value >> i) & 1U) != 0 ? '1' : '0';
        }
    }
    if (bits.size() < width) {
        return std::string(width - bits.size(), '0') + bits;
    }
    std::size_t extra = bits.size() - width;
    return bits.find('1') < extra ? std::string{} : bits.substr(extra);
}

} // namespace

// The initial words of a memory in the order its range is written; null where none is set.
std::vector<hb::ir::expr *> &lowerer::memory_values(const symbol &memory)
{
    std::vector<hb::ir::expr *> &words = memory_values_[memory.name];
    long long depth = memory.first.value - memory.last.value;
    depth = (depth < 0 ? -depth : depth) + 1;
    if (words.empty() && depth > 0 && depth <= max_words) {
        words.resize(static_cast<std::size_t>(depth), nullptr);
    }
    if (!memory.first.is_constant() || !memory.last.is_constant()) {
        require(hb::ir::binary_op::EQ, memory.first, constant_amount(memory.first.value));
        require(hb::ir::binary_op::EQ, memory.last, constant_amount(memory.last.value));
    }
    return words;
}

void lowerer::initial_assignment(const stmt &s)
{
    const expr &to = *s.target;
    bool is_word = to.kind == expr_kind::BIT_SELECT && to.a->kind == expr_kind::NAME;
    symbol *signal = nullptr;
    if (to.kind == expr_kind::NAME) {
        signal = find(to.text);
    } else if (is_word) {
        signal = find(to.a->text);
    }
    if (!signal || signal->is_constant() || signal->is_memory != is_word ||
        !is_constant_expression(*s.value) || (is_word && !is_constant_expression(*to.b))) {
        error(s.loc, "'initial' can only set a whole signal, or a memory word, to a constant");
        return;
    }
    require_defaults(s.value);
    hb::ir::expr *value = assigned_value(*s.value, signal->width);
    if (!is_word) {
        signal->is_used = true;
        initial_values_[signal->name] = value;
        return;
    }
    std::vector<hb::ir::expr *> &words = memory_values(*signal);
    long long index = evaluate(*to.b).value;
    long long at = signal->first.value <= signal->last.value ? index - signal->first.value
                                                             : signal->first.value - index;
    if (at < 0 || at >= static_cast<long long>(words.size())) {
        error(s.loc, std::format("'{}' has no word {}", signal->name, index));
        return;
    }
    words[static_cast<std::size_t>(at)] = value;
}

void lowerer::initial_loop(const stmt &s)
{
    unroll(s, [this](const stmt &body) { lower_initial(body); });
}

// $readmemh/$readmemb("file", memory [, start [, end]]): the file is read now.
void lowerer::read_memory(const stmt &s)
{
    symbol *memory =
        s.args.size() >= 2 && s.args[1]->kind == expr_kind::NAME ? find(s.args[1]->text) : nullptr;
    if (!memory || !memory->is_memory || s.args[0]->kind != expr_kind::STRING) {
        error(s.loc, std::format("'${}' needs a file name in quotes and a memory", s.name));
        return;
    }
    std::filesystem::path name(std::string(s.args[0]->text));
    std::filesystem::path beside =
        std::filesystem::path(std::string(s.loc.file)).parent_path() / name;
    hb::common::source_manager sources;
    auto file = sources.load(std::filesystem::exists(beside) ? beside.string() : name.string());
    if (!file) {
        error(s.loc, std::format("can't open '{}'", name.string()));
        return;
    }
    std::vector<hb::ir::expr *> &words = memory_values(*memory);
    long long low = std::min(memory->first.value, memory->last.value);
    long long high = std::max(memory->first.value, memory->last.value);
    long long address = s.args.size() > 2 ? evaluate(*s.args[2]).value : low;
    long long last = s.args.size() > 3 ? evaluate(*s.args[3]).value : high;
    unsigned digit_width = s.name == "readmemh" ? 4 : 1;
    std::size_t pos = 0;
    std::string_view text = sources.text(*file);
    for (std::string word = next_word(text, pos); !word.empty(); word = next_word(text, pos)) {
        bool is_address = word.front() == '@';
        std::string bits =
            word_bits(is_address ? word.substr(1) : word, is_address ? 4 : digit_width,
                      is_address ? 62 : static_cast<std::size_t>(memory->width.value));
        if (bits.empty()) {
            error(s.loc, std::format("'{}' in '{}' isn't a value that fits the memory", word,
                                     name.string()));
            return;
        }
        if (is_address) {
            address = std::stoll(bits, nullptr, 2);
            continue;
        }
        if (address < low || address > high || address > last) {
            error(s.loc, std::format("'{}' holds more words than fit", name.string()));
            return;
        }
        long long at = memory->first.value <= memory->last.value ? address - memory->first.value
                                                                 : memory->first.value - address;
        words[static_cast<std::size_t>(at)] = literal(keep(bits), memory->width);
        ++address;
    }
}

// The loops of a branch that isn't taken are never lowered, but their counters are still only
// counters: no signal is declared for one.
void lowerer::note_counters(const stmt *s)
{
    if (!s) {
        return;
    }
    if (s->kind == stmt_kind::FOR && s->start && s->start->target->kind == expr_kind::NAME) {
        if (symbol *counter = find(s->start->target->text)) {
            counter->is_loop_counter = true;
        }
    }
    for (const stmt *inner : s->body) {
        note_counters(inner);
    }
    note_counters(s->then_body);
    note_counters(s->else_body);
}

// 'initial' may only give signals their starting values.
void lowerer::lower_initial(const stmt &s)
{
    switch (s.kind) {
    case stmt_kind::BLOCK:
        for (const stmt *inner : s.body) {
            lower_initial(*inner);
        }
        break;
    case stmt_kind::ASSIGN:
        initial_assignment(s);
        break;
    case stmt_kind::IF:
        if (!is_constant_expression(*s.value)) {
            error(s.loc, "a condition in 'initial' must be a constant");
            break;
        }
        require_defaults(s.value);
        if (evaluate(*s.value).value != 0) {
            lower_initial(*s.then_body);
            note_counters(s.else_body);
        } else {
            note_counters(s.then_body);
            if (s.else_body) {
                lower_initial(*s.else_body);
            }
        }
        break;
    case stmt_kind::FOR:
        initial_loop(s);
        break;
    case stmt_kind::SYSTEM_TASK:
        if (s.name == "readmemh" || s.name == "readmemb") {
            read_memory(s);
        } else {
            warn(s.loc, std::format("'${}' only matters to a simulation and is dropped", s.name),
                 "SYSTASK");
        }
        break;
    case stmt_kind::EMPTY:
        break;
    case stmt_kind::CASE:
    case stmt_kind::TASK_CALL:
    case stmt_kind::WHILE:
    case stmt_kind::REPEAT:
    case stmt_kind::RETURN:
        error(s.loc, "this isn't supported in an 'initial' block");
        break;
    }
}

} // namespace hb::verilog
