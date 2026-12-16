// lower_stmt.cpp - assignments, 'if' and 'case'.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

#include "verilog/process_analysis.hpp"

namespace hb::verilog
{

namespace
{

using ir_kind = hb::ir::stmt_kind;

// The parts of '{a, b}', nested or not, most significant first.
void flatten_target(const expr &e, std::vector<const expr *> &out)
{
    if (e.kind != expr_kind::CONCAT) {
        out.push_back(&e);
        return;
    }
    for (const expr *part : e.args) {
        flatten_target(*part, out);
    }
}

// `value` as `width` bits, MSB first.
std::string bits_of(long long value, long long width)
{
    std::string bits;
    for (long long i = width - 1; i >= 0; --i) {
        bits += ((value >> std::min(i, 63LL)) & 1) != 0 ? '1' : '0';
    }
    return bits;
}

} // namespace

std::span<hb::ir::stmt *> lowerer::lower_body(const stmt *s, process_use &use)
{
    std::vector<hb::ir::stmt *> out;
    if (s) {
        lower_statement(*s, out, use);
    }
    return hb::common::make_array<hb::ir::stmt *>(arena_, out);
}

void lowerer::lower_statement(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    switch (s.kind) {
    case stmt_kind::BLOCK:
        for (const stmt *inner : s.body) {
            lower_statement(*inner, out, use);
        }
        break;
    case stmt_kind::ASSIGN:
        lower_assignment(s, out, use);
        break;
    case stmt_kind::IF:
        lower_if(s, out, use);
        break;
    case stmt_kind::CASE:
        lower_case(s, out, use);
        break;
    case stmt_kind::SYSTEM_TASK:
        if (options_.error_on_system_task) {
            error(s.loc, std::format("--opt sys-task=error: '${}' isn't allowed", s.name));
        }
        warn(s.loc, std::format("'${}' only matters to a simulation and is dropped", s.name),
             "SYSTASK");
        break;
    case stmt_kind::TASK_CALL:
        lower_task(s, out, use);
        break;
    case stmt_kind::FOR:
        lower_for(s, out, use);
        break;
    case stmt_kind::WHILE:
        lower_while(s, out, use);
        break;
    case stmt_kind::REPEAT:
        lower_repeat(s, out, use);
        break;
    case stmt_kind::RETURN:
        lower_return(s, out);
        break;
    case stmt_kind::EMPTY:
        break;
    }
}

void lowerer::lower_return(const stmt &s, std::vector<hb::ir::stmt *> &out)
{
    if (!result_ || !s.value) {
        error(s.loc, "'return' is only supported with a value, in a function");
        return;
    }
    auto *made = arena_.make<hb::ir::stmt>();
    made->kind = ir_kind::RETURN_STMT;
    made->value = assigned_value(*s.value, result_->width);
    made->line = line_of(s.loc);
    out.push_back(made);
}

hb::ir::stmt *lowerer::assignment(const target &to, hb::ir::expr *value, location loc)
{
    auto *s = arena_.make<hb::ir::stmt>();
    s->kind = ir_kind::ASSIGN;
    s->target = to.signal->name;
    s->target_expr = to.select;
    s->is_variable = to.signal->is_temporary;
    s->value = value;
    s->line = line_of(loc);
    return s;
}

// '{a, b} = x' computes x once into a variable and hands each target its bits.
void lowerer::lower_assignment(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    std::vector<const expr *> parts;
    flatten_target(*s.target, parts);
    std::vector<target> targets;
    amount total = constant_amount(0);
    for (const expr *part : parts) {
        target to;
        if (!lower_target(*part, to)) {
            return;
        }
        if (to.signal->kind != symbol_kind::VARIABLE) {
            error(part->loc, std::format("'{}' is a wire; assign to it outside 'always', or "
                                         "declare it 'reg'",
                                         to.signal->name));
        }
        total = add(total, to.width);
        targets.push_back(to);
        if (!to.signal->is_temporary) {
            (s.is_blocking ? use.blocking : use.nonblocking).insert(to.signal->name);
        } else if (!s.is_blocking) {
            error(part->loc, "a task's or function's own variable is assigned with '='");
        }
    }
    hb::ir::expr *value = assigned_value(*s.value, total);
    if (targets.size() == 1) {
        out.push_back(assignment(targets.front(), value, s.loc));
        return;
    }
    hb::ir::signal temp = vector_signal(
        unique_name(std::format("{}_cat", targets.front().signal->name)), {total, false}, s.loc);
    process_locals_.push_back(temp);
    auto *store = arena_.make<hb::ir::stmt>();
    store->kind = ir_kind::ASSIGN;
    store->target = temp.name;
    store->value = value;
    store->is_variable = true;
    store->line = line_of(s.loc);
    out.push_back(store);
    amount above = total;
    for (const target &to : targets) {
        out.push_back(assignment(to, field_of(temp.name, total, above, to.width), s.loc));
        above = subtract(above, to.width);
    }
}

// 'else if' chains become one statement with several branches.
void lowerer::lower_if(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    std::vector<hb::ir::if_branch> branches;
    const stmt *at = &s;
    while (at && at->kind == stmt_kind::IF) {
        hb::ir::if_branch branch;
        branch.condition = lower_condition(*at->value);
        branch.body = lower_body(at->then_body, use);
        branch.line = line_of(at->loc);
        branches.push_back(branch);
        at = at->else_body;
    }
    if (at && at->kind != stmt_kind::EMPTY) {
        hb::ir::if_branch otherwise;
        otherwise.body = lower_body(at, use);
        otherwise.line = line_of(at->loc);
        branches.push_back(otherwise);
    }
    auto *result = arena_.make<hb::ir::stmt>();
    result->kind = ir_kind::IF_STMT;
    result->branches = hb::common::make_array<hb::ir::if_branch>(arena_, branches);
    result->line = line_of(s.loc);
    out.push_back(result);
}

void lowerer::lower_case(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    expression_type type = self_type(*s.value);
    for (const case_item &item : s.items) {
        for (const expr *value : item.values) {
            expression_type other = self_type(*value);
            type.width = larger(type.width, other.width, value->loc);
            type.is_signed = type.is_signed && other.is_signed;
        }
    }
    narrow_case(s, type);
    auto *result = arena_.make<hb::ir::stmt>();
    result->line = line_of(s.loc);
    if (!lower_exact_case(s, *result, type, use) && !lower_pattern_case(s, *result, type, use)) {
        lower_matching_case(s, *result, type, use);
    }
    // A clocked block holds its registers when nothing matches, which is right as it is.
    if (!is_clocked_) {
        close_case(s, *result, type);
    }
    out.push_back(result);
}

// A constant of the selector's width keeps its name; any other becomes its bits.
hb::ir::expr *lowerer::case_choice_value(const expr &value, const expression_type &type)
{
    if (value.kind == expr_kind::NUMBER) {
        return lower_number(value, type.width, type.is_signed);
    }
    const symbol *named = find(value.text);
    if (!named->is_integer && named->width.is_same(type.width)) {
        return lower_name(value);
    }
    return literal(keep(bits_of(named->value.value, type.width.value)), type.width);
}

// A VHDL 'case' needs distinct constant choices; false, having lowered nothing, if it has not.
bool lowerer::lower_exact_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                               process_use &use)
{
    if (s.matching != case_kind::EXACT || !type.width.is_constant()) {
        return false;
    }
    std::set<std::string> seen;
    for (const case_item &item : s.items) {
        for (const expr *value : item.values) {
            const symbol *named = value->kind == expr_kind::NAME ? find(value->text) : nullptr;
            bool is_name = named && named->kind == symbol_kind::LOCALPARAM;
            if (value->kind != expr_kind::NUMBER && !is_name) {
                return false;
            }
            std::string bits;
            if (value->kind == expr_kind::NUMBER) {
                bits = lower_number(*value, type.width, type.is_signed)->text;
                if (bits.find_first_of("xz") != std::string::npos) {
                    error(value->loc, "a case item with x or z never matches; use casez");
                }
            } else if (named->value.is_constant()) {
                bits = bits_of(named->value.value, type.width.value);
            }
            if (bits.empty() || !seen.insert(bits).second) {
                return false;
            }
        }
    }
    result.kind = ir_kind::CASE_STMT;
    result.selector = lower_expr(*s.value, type.width, type.is_signed);
    std::vector<hb::ir::case_choice> choices;
    for (const case_item &item : s.items) {
        hb::ir::case_choice choice;
        std::vector<hb::ir::expr *> values;
        for (const expr *value : item.values) {
            values.push_back(case_choice_value(*value, type));
        }
        choice.values = hb::common::make_array<hb::ir::expr *>(arena_, values);
        choice.is_others = item.values.empty();
        choice.body = lower_body(item.body, use);
        choice.line = line_of(item.loc);
        choices.push_back(choice);
    }
    // VHDL wants 'others' last.
    std::stable_partition(choices.begin(), choices.end(),
                          [](const hb::ir::case_choice &c) { return !c.is_others; });
    result.cases = hb::common::make_array<hb::ir::case_choice>(arena_, choices);
    return true;
}

// A casez or casex whose items no value matches twice is VHDL-2008's 'case?', with '-' for
// the bits to ignore. False, having lowered nothing, if it isn't one.
bool lowerer::lower_pattern_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                                 process_use &use)
{
    if (!options_.matching_case || s.matching == case_kind::EXACT || !type.width.is_constant() ||
        type.width.value < 2 || is_constant_expression(*s.value)) {
        return false;
    }
    std::vector<std::vector<std::string>> patterns;
    std::vector<std::string> seen;
    for (const case_item &item : s.items) {
        patterns.emplace_back();
        for (const expr *value : item.values) {
            if (value->kind != expr_kind::NUMBER) {
                return false;
            }
            std::string bits(lower_number(*value, type.width, type.is_signed)->text);
            for (char &bit : bits) {
                if (bit == 'z' || (bit == 'x' && s.matching == case_kind::X)) {
                    bit = '-';
                } else if (bit == 'x') {
                    return false; // lower_matching_case reports it
                }
            }
            auto overlaps = [&](const std::string &other) {
                for (std::size_t i = 0; i < bits.size(); ++i) {
                    if (bits[i] != '-' && other[i] != '-' && bits[i] != other[i]) {
                        return false;
                    }
                }
                return true;
            };
            if (std::any_of(seen.begin(), seen.end(), overlaps)) {
                return false; // the first item to match wins, which 'case?' can't say
            }
            seen.push_back(bits);
            patterns.back().push_back(bits);
        }
    }
    result.kind = ir_kind::CASE_STMT;
    result.is_matching = true;
    result.selector = lower_expr(*s.value, type.width, type.is_signed);
    std::vector<hb::ir::case_choice> choices;
    for (std::size_t i = 0; i < s.items.size(); ++i) {
        hb::ir::case_choice choice;
        std::vector<hb::ir::expr *> values;
        for (const std::string &bits : patterns[i]) {
            values.push_back(literal(keep(bits), type.width));
        }
        choice.values = hb::common::make_array<hb::ir::expr *>(arena_, values);
        choice.is_others = s.items[i].values.empty();
        choice.body = lower_body(s.items[i].body, use);
        choice.line = line_of(s.items[i].loc);
        choices.push_back(choice);
    }
    std::stable_partition(choices.begin(), choices.end(),
                          [](const hb::ir::case_choice &c) { return !c.is_others; });
    result.cases = hb::common::make_array<hb::ir::case_choice>(arena_, choices);
    return true;
}

// 'case (t)' with 2-bit 't' and items 0 to 3 compares 32 bits as written. The upper ones are
// zero on both sides, so the selector's own width says the same and can be covered.
void lowerer::narrow_case(const stmt &s, expression_type &type)
{
    expression_type own = self_type(*s.value);
    if (s.matching != case_kind::EXACT || type.is_signed || !type.width.is_constant() ||
        !own.width.is_constant() || own.width.value >= type.width.value || own.width.value > 62) {
        return;
    }
    for (const case_item &item : s.items) {
        for (const expr *value : item.values) {
            bool is_number = value->kind == expr_kind::NUMBER;
            if (!is_number && !is_constant_expression(*value)) {
                return;
            }
            if (is_number) {
                auto extra = static_cast<long long>(value->bits.size()) - own.width.value;
                if (extra > 0 &&
                    value->bits.substr(0, static_cast<std::size_t>(extra)).find_first_not_of('0') !=
                        std::string_view::npos) {
                    return;
                }
                continue;
            }
            amount constant = evaluate(*value);
            if (!constant.is_constant() || constant.value < 0 ||
                constant.value >= (1LL << own.width.value)) {
                return;
            }
        }
    }
    type.width = own.width;
}

// Whether the items' patterns leave no 0/1 value of the selector out.
bool lowerer::covers_all_values(const stmt &s, const expression_type &type)
{
    constexpr long long max_width = 12; // each value is tried
    if (!type.width.is_constant() || type.width.value > max_width) {
        return false;
    }
    std::vector<std::string> patterns;
    for (const case_item &item : s.items) {
        for (const expr *value : item.values) {
            if (value->kind != expr_kind::NUMBER) {
                return false;
            }
            std::string bits(lower_number(*value, type.width, type.is_signed)->text);
            for (char &bit : bits) {
                bool is_wild = (bit == 'z' && s.matching != case_kind::EXACT) ||
                               (bit == 'x' && s.matching == case_kind::X);
                bit = is_wild ? '-' : bit;
            }
            patterns.push_back(bits);
        }
    }
    for (long long v = 0; v < (1LL << type.width.value); ++v) {
        std::string_view tried = number_bits(v, type.width.value);
        bool is_matched = std::any_of(patterns.begin(), patterns.end(), [&](const std::string &p) {
            return std::equal(p.begin(), p.end(), tried.begin(),
                              [](char want, char bit) { return want == '-' || want == bit; });
        });
        if (!is_matched) {
            return false;
        }
    }
    return true;
}

// VHDL counts 'U', 'X' and the rest as values of their own, so a combinational 'case' that
// covers every 0 and 1 still infers a latch unless a branch takes what is left. The last one
// does; so too under 'full_case', which promises that nothing else occurs.
void lowerer::close_case(const stmt &s, hb::ir::stmt &result, const expression_type &type)
{
    bool has_default = std::any_of(s.items.begin(), s.items.end(),
                                   [](const case_item &item) { return item.values.empty(); });
    if (has_default || s.items.empty()) {
        return;
    }
    bool is_covered =
        result.kind == ir_kind::CASE_STMT ? is_exhaustive(result) : covers_all_values(s, type);
    if (!is_covered && !s.is_full_case) {
        return;
    }
    if (result.kind == ir_kind::CASE_STMT) {
        result.cases.back().is_others = true;
        result.cases.back().values = {};
    } else if (result.branches.size() > 1) {
        result.branches.back().condition = nullptr;
    } else {
        result.branches.front().condition = literal("1", constant_amount(1));
    }
    if (!is_covered) {
        warn(s.loc,
             "full_case: a value no item matches takes the last item's branch here, where a "
             "simulation of the Verilog would keep the old values",
             "ATTRIBUTE");
    }
}

// Whether the selector matches `value`, ignoring the bits a casez or casex says to ignore.
hb::ir::expr *lowerer::match_condition(const stmt &s, const expr &value,
                                       const expression_type &type)
{
    amount one = constant_amount(1);
    hb::ir::expr *selector = lower_expr(*s.value, type.width, type.is_signed);
    bool has_unknown =
        value.kind == expr_kind::NUMBER && value.bits.find_first_of("xz") != std::string_view::npos;
    if (!has_unknown) {
        hb::ir::expr *item = lower_expr(value, type.width, type.is_signed);
        bool is_flipped = s.value->kind == expr_kind::NUMBER;
        return binary(hb::ir::binary_op::EQ, is_flipped ? item : selector,
                      is_flipped ? selector : item, one, type.is_signed);
    }
    std::string bits(lower_number(value, type.width, type.is_signed)->text);
    std::string mask = bits;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        bool is_wild = bits[i] == 'z' || (bits[i] == 'x' && s.matching == case_kind::X);
        if (bits[i] == 'x' && !is_wild) {
            error(value.loc, "an x in a case item never matches here");
        }
        mask[i] = is_wild ? '0' : '1';
        bits[i] = is_wild ? '0' : bits[i];
    }
    hb::ir::expr *masked = binary(hb::ir::binary_op::LOGICAL_AND, selector,
                                  literal(keep(mask), type.width), type.width, false);
    return binary(hb::ir::binary_op::EQ, masked, literal(keep(bits), type.width), one, false);
}

// Everything else is Verilog's own meaning: the first item that matches, in order.
void lowerer::lower_matching_case(const stmt &s, hb::ir::stmt &result, const expression_type &type,
                                  process_use &use)
{
    std::vector<hb::ir::if_branch> branches;
    const case_item *fallback = nullptr;
    for (const case_item &item : s.items) {
        if (item.values.empty()) {
            fallback = &item;
            continue;
        }
        hb::ir::if_branch branch;
        for (const expr *value : item.values) {
            hb::ir::expr *test = match_condition(s, *value, type);
            branch.condition = branch.condition
                                   ? binary(hb::ir::binary_op::LOGICAL_OR, branch.condition, test,
                                            constant_amount(1), false)
                                   : test;
        }
        branch.body = lower_body(item.body, use);
        branch.line = line_of(item.loc);
        branches.push_back(branch);
    }
    if (fallback) {
        hb::ir::if_branch otherwise;
        otherwise.body = lower_body(fallback->body, use);
        otherwise.line = line_of(fallback->loc);
        branches.push_back(otherwise);
    }
    result.kind = ir_kind::IF_STMT;
    if (branches.size() == 1 && !branches.front().condition) {
        hb::ir::expr *always = literal("1", constant_amount(1));
        branches.front().condition = always;
    }
    result.branches = hb::common::make_array<hb::ir::if_branch>(arena_, branches);
}

} // namespace hb::verilog
