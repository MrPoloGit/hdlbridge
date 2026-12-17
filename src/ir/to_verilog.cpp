// to_verilog.cpp - rewrites an IR module into what Verilog-2005 can say.
// SPDX-License-Identifier: Apache-2.0
#include "ir/to_verilog.hpp"

#include <algorithm>
#include <cctype>
#include <format>

#include "common/case.hpp"
#include "ir/verilog_lowerer.hpp"
#include "ir/walk.hpp"

namespace hb::ir
{

using hb::common::make_array;
using hb::common::to_lower;

std::vector<std::string> lower_for_verilog(module &m, std::span<const type_package *const> packages,
                                           hb::common::arena &arena,
                                           std::vector<lowering_warning> &warnings,
                                           const verilog_options &options)
{
    verilog_lowerer lowerer(m, arena, options);
    std::vector<std::string> errors = lowerer.run(packages);
    warnings = lowerer.warnings();
    return errors;
}

namespace
{

type int_type()
{
    type t;
    t.width = 32;
    t.is_signed = true;
    t.is_vector = true;
    return t;
}

} // namespace

std::string verilog_lowerer::key(std::string_view name) const
{
    return m_.is_case_sensitive ? std::string(name) : to_lower(name);
}

void verilog_lowerer::collect_types(std::span<const type_package *const> packages)
{
    auto add_records = [&](std::span<record_type> records) {
        for (const record_type &r : records) {
            records_[key(r.name)] = &r;
        }
    };
    auto add_enums = [&](std::span<enum_type> enums) {
        for (const enum_type &e : enums) {
            for (std::size_t i = 0; i < e.literals.size(); ++i) {
                type kind;
                kind.width = e.width;
                kind.is_vector = true;
                literal_index_[key(e.literals[i])] = literals_.size();
                literals_.push_back({e.literals[i], static_cast<int>(i), kind});
            }
        }
    };
    add_records(m_.record_types);
    add_enums(m_.enum_types);
    for (const type_package *package : packages) {
        add_records(package->record_types);
        add_enums(package->enum_types);
    }
}

// A declared type as Verilog holds it: a record is a vector, an enumeration its encoding.
type verilog_lowerer::flat(type t, std::string_view what)
{
    t.enum_type_name = {};
    if (t.record_type_name.empty()) {
        return t;
    }
    std::optional<position> width = type_width(t, false);
    t.record_type_name = {};
    t.is_signed = false;
    t.is_vector = true;
    t.low = 0;
    if (!width) {
        fail(std::format("the record type of '{}' has no width", what));
    } else if (width->symbolic) {
        t.width_hi_expr = position_expr(plus(*width, position{-1, nullptr}));
        t.width_lo_expr = int_const(0);
    } else {
        t.width = static_cast<int>(width->constant);
    }
    return t;
}

template <typename T> std::optional<type> verilog_lowerer::lower_target(T &item)
{
    expr *tree = item.target_expr;
    if (!tree) {
        tree = name_ref(item.target);
        if (item.index) {
            expr *element = make(expr_kind::INDEX);
            element->a = tree;
            element->b = item.index;
            tree = element;
        } else if (!item.field.empty()) {
            expr *field = make(expr_kind::FIELD);
            field->a = tree;
            field->text = item.field;
            tree = field;
        }
    }
    std::optional<type> expected = type_of(tree);
    lvalue_ = true;
    expr *out = rewrite(tree, nullptr);
    lvalue_ = false;
    item.index = nullptr;
    item.field = {};
    if (out->kind == expr_kind::NAME) {
        item.target = out->text;
        item.target_expr = nullptr;
    } else {
        item.target_expr = out;
    }
    return expected;
}

bool verilog_lowerer::is_whole_memory(std::string_view target, const expr *index,
                                      std::string_view field, const expr *target_expr) const
{
    const bound_name *bound = lookup(target);
    return !target_expr && !index && field.empty() && bound && bound->kind.array_depth > 0 &&
           !bound->packed;
}

// 'memory <= (others => word)' or 'memory <= other_memory', which Verilog writes word by word.
std::optional<memory_words> verilog_lowerer::memory_words_of(std::string_view name, expr *value)
{
    const type &mem = lookup(name)->kind;
    type word = mem;
    word.array_depth = 0;
    memory_words out;
    out.memory = name;
    out.variable = store(std::format("hb_word_{}", flag_count_++));
    // The bounds are shared with the declaration, never changed.
    expr *left = mem.array_left_expr ? shared(mem.array_left_expr) : int_const(mem.array_left);
    expr *right = mem.array_right_expr ? shared(mem.array_right_expr) : int_const(mem.array_right);
    out.first = mem.array_descending ? right : left;
    out.last = mem.array_descending ? left : right;
    if (value->kind == expr_kind::PATTERN && value->keys.size() == 1 && !value->keys[0]) {
        out.value = sized(rewrite(value->args[0], &word), word);
        return out;
    }
    const bound_name *other = value->kind == expr_kind::NAME ? lookup(value->text) : nullptr;
    if (other && other->kind.array_depth > 0 && !other->packed) {
        expr *element = make(expr_kind::INDEX);
        element->a = value;
        element->b = name_ref(out.variable);
        out.value = element;
        return out;
    }
    fail(std::format("the assignment to the whole array '{}' is not supported in Verilog output "
                     "yet",
                     name));
    return std::nullopt;
}

void verilog_lowerer::memory_loop(stmt &s)
{
    std::optional<memory_words> words = memory_words_of(s.target, s.value);
    if (!words) {
        return;
    }
    stmt *word = assign_stmt(words->memory, words->value);
    word->is_variable = s.is_variable;
    expr *element = make(expr_kind::INDEX);
    element->a = name_ref(words->memory);
    element->b = name_ref(words->variable);
    word->target_expr = element;
    s.kind = stmt_kind::FOR_LOOP;
    s.loop_var = words->variable;
    s.loop_ascending = true;
    s.loop_first_expr = words->first;
    s.loop_last_expr = words->last;
    s.body = make_array<stmt *>(arena_, std::vector<stmt *>{word});
    s.value = nullptr;
}

// The concurrent form of the same: a generate loop of one assignment.
generate *verilog_lowerer::memory_generate(const concurrent_assign &a)
{
    std::optional<memory_words> words = memory_words_of(a.target, a.value);
    if (!words) {
        return nullptr;
    }
    concurrent_assign word;
    word.value = words->value;
    expr *element = make(expr_kind::INDEX);
    element->a = name_ref(words->memory);
    element->b = name_ref(words->variable);
    word.target_expr = element;
    word.line = a.line;
    auto *loop = arena_.make<generate>();
    loop->label = store(std::format("hb_fill_{}", flag_count_++));
    loop->genvar = words->variable;
    loop->first = words->first;
    loop->last = words->last;
    loop->line = a.line;
    generate_arm arm;
    arm.body.assigns = make_array<concurrent_assign>(arena_, std::vector<concurrent_assign>{word});
    loop->arms = make_array<generate_arm>(arena_, std::vector<generate_arm>{arm});
    return loop;
}

void verilog_lowerer::lower_stmt(stmt &s, const type *result)
{
    switch (s.kind) {
    case stmt_kind::ASSIGN: {
        if (is_whole_memory(s.target, s.index, s.field, s.target_expr)) {
            memory_loop(s);
            return;
        }
        std::optional<type> expected = lower_target(s);
        s.value = rewrite(s.value, expected ? &*expected : nullptr);
        return;
    }
    case stmt_kind::IF_STMT:
        for (if_branch &b : s.branches) {
            b.condition = rewrite(b.condition, nullptr);
            lower_stmts(b.body, result);
        }
        return;
    case stmt_kind::CASE_STMT: {
        std::optional<type> selected = type_of(s.selector);
        s.selector = rewrite(s.selector, nullptr);
        for (case_choice &c : s.cases) {
            for (expr *&value : c.values) {
                value = rewrite(value, selected ? &*selected : nullptr);
            }
            lower_stmts(c.body, result);
        }
        return;
    }
    case stmt_kind::ASSERT_STMT: {
        s.value = rewrite(s.value, nullptr);
        for (expr *&arg : s.assert_args) {
            arg = rewrite(arg, nullptr);
        }
        return;
    }
    case stmt_kind::FOR_LOOP:
        s.loop_first_expr = rewrite(s.loop_first_expr, nullptr);
        s.loop_last_expr = rewrite(s.loop_last_expr, nullptr);
        push_scope();
        declare(s.loop_var, int_type());
        lower_stmts(s.body, result);
        pop_scope();
        return;
    case stmt_kind::RETURN_STMT:
        s.value = rewrite(s.value, result);
        return;
    case stmt_kind::WHILE_LOOP:
        s.value = rewrite(s.value, nullptr);
        lower_stmts(s.body, result);
        return;
    default:
        return;
    }
}

void verilog_lowerer::lower_stmts(std::span<stmt *> body, const type *result)
{
    for (stmt *s : body) {
        if (done_.insert(s).second) {
            lower_stmt(*s, result);
        }
    }
}

void verilog_lowerer::lower_process(process &p)
{
    push_scope();
    for (const signal &local : p.locals) {
        declare(local.name, local.kind);
    }
    lower_stmts(p.body, nullptr);
    std::vector<signal> locals(p.locals.begin(), p.locals.end());
    p.body = remove_jumps(p.body, {}, locals);
    for (signal &local : locals) {
        local.kind = flat(local.kind, local.name);
    }
    p.locals = make_array<signal>(arena_, locals);
    pop_scope();
}

void verilog_lowerer::lower_function(function &f)
{
    bool strings = f.return_type.is_string;
    for (const param &p : f.params) {
        strings = strings || p.kind.is_string;
    }
    if (strings) {
        fail(std::format("function '{}' works on VHDL strings, which Verilog output has no type "
                         "for, and something other than an assertion message uses it",
                         f.name));
        return;
    }
    push_scope();
    for (const param &p : f.params) {
        declare(p.name, p.kind, p.kind.array_depth > 0);
    }
    for (const signal &local : f.locals) {
        declare(local.name, local.kind);
    }
    lower_stmts(f.body, &f.return_type);
    std::vector<signal> locals(f.locals.begin(), f.locals.end());
    f.body = remove_jumps(f.body, f.name, locals);
    for (signal &local : locals) {
        local.kind = flat(local.kind, local.name);
    }
    for (param &p : f.params) {
        p.kind = p.kind.array_depth > 0 ? pack_array(p.kind) : flat(p.kind, p.name);
    }
    f.locals = make_array<signal>(arena_, locals);
    f.return_type = flat(f.return_type, f.name);
    pop_scope();
}

void verilog_lowerer::lower_instance(instance &inst, std::vector<signal> &wires,
                                     std::vector<concurrent_assign> &drivers)
{
    for (connection &c : inst.generics) {
        c.actual = rewrite(c.actual, nullptr);
    }
    std::vector<connection> expanded;
    for (const connection &c : inst.ports) {
        expand_port_connection(c, expanded);
    }
    inst.ports = make_array<connection>(arena_, expanded);
    for (connection &c : inst.ports) {
        const bound_name *array =
            c.actual && c.actual->kind == expr_kind::NAME ? lookup(c.actual->text) : nullptr;
        if (array && array->kind.array_depth > 0 && !array->packed) {
            pack_array_actual(c, inst, wires, drivers);
            continue;
        }
        c.actual = rewrite(c.actual, nullptr);
        expr *root = c.actual;
        while (root && root->kind != expr_kind::NAME && root->a) {
            root = root->a;
        }
        bool reg_target =
            root && root->kind == expr_kind::NAME && procedural_.contains(key(root->text));
        if (c.dir != port_dir::OUTPUT || !reg_target) {
            continue;
        }
        // A port cannot drive a 'reg': it drives a wire of its own, which a process then copies.
        std::optional<long long> width = known_width(c.actual);
        if (!width) {
            fail(std::format("the width of what output '{}' of '{}' drives is not known", c.name,
                             inst.label));
            continue;
        }
        signal wire;
        wire.name = store(std::format("hb_pin_{}", flag_count_++));
        wire.kind.width = static_cast<int>(*width);
        wire.kind.is_vector = *width > 1;
        wires.push_back(wire);
        concurrent_assign copy;
        copy.value = name_ref(wire.name);
        copy.target = root->text;
        copy.target_expr = c.actual->kind == expr_kind::NAME ? nullptr : c.actual;
        copy.line = inst.line;
        drivers.push_back(copy);
        c.actual = name_ref(wire.name);
    }
}

// A memory connected to an array port. With `array-port=flatten` the port is one vector: an input
// gets the words joined, left element first; an output drives a wire, which the words copy.
void verilog_lowerer::pack_array_actual(connection &c, instance &inst, std::vector<signal> &wires,
                                        std::vector<concurrent_assign> &drivers)
{
    const std::string_view name = c.actual->text;
    const type kind = lookup(name)->kind;
    if (options_.arrays != array_ports::FLATTEN) {
        fail(std::format("the array '{}' is connected to port '{}' of '{}', which Verilog output "
                         "can only take whole with '--opt array-port=flatten'",
                         name, c.name, inst.label));
        return;
    }
    if (kind.array_left_expr || kind.array_right_expr) {
        fail(std::format("the bounds of array '{}' depend on a generic, so it cannot be joined "
                         "into a port",
                         name));
        return;
    }
    type element = kind;
    element.array_depth = 0;
    std::optional<position> width = type_width(element, true);
    if (!width || width->symbolic) {
        fail(std::format("the width of the words of '{}' depends on a generic", name));
        return;
    }
    auto index_of = [&](int k) {
        return kind.array_descending ? kind.array_left - k : kind.array_left + k;
    };
    if (c.dir == port_dir::INPUT) {
        expr *joined = nullptr;
        for (int k = 0; k < kind.array_depth; ++k) {
            expr *word = make(expr_kind::INDEX);
            word->a = c.actual;
            word->b = int_const(index_of(k));
            word = rewrite(word, nullptr);
            joined = joined ? binary(binary_op::CONCAT, joined, word) : word;
        }
        c.actual = joined;
        return;
    }
    if (c.dir == port_dir::INOUT || procedural_.contains(key(name))) {
        fail(
            std::format("the array '{}' is driven by '{}' of '{}' and by a process, or the port is "
                        "'inout', which cannot be joined into a port",
                        name, c.name, inst.label));
        return;
    }
    signal wire;
    wire.name = store(std::format("hb_pin_{}", flag_count_++));
    wire.kind = pack_array(kind);
    wires.push_back(wire);
    for (int k = 0; k < kind.array_depth; ++k) {
        concurrent_assign copy;
        copy.target = name;
        copy.index = int_const(index_of(k));
        std::optional<position> at = array_offset(kind, copy.index);
        copy.value = make_window(name_ref(wire.name), at.value_or(position{}), *width);
        copy.line = inst.line;
        drivers.push_back(copy);
    }
    c.actual = name_ref(wire.name);
}

// An array that Verilog holds as one vector: a localparam, a function argument, a record field.
type verilog_lowerer::pack_array(type t)
{
    std::optional<position> width = type_width(t, true);
    t = flat(t, "an array");
    t.array_depth = 0;
    t.array_left_expr = nullptr;
    t.array_right_expr = nullptr;
    t.is_vector = true;
    t.low = 0;
    t.is_signed = false;
    t.width_expr = {};
    t.width_hi_expr = nullptr;
    t.width_lo_expr = nullptr;
    if (width && !width->symbolic) {
        t.width = static_cast<int>(width->constant);
    } else if (width) {
        t.width_hi_expr = position_expr(plus(*width, position{-1, nullptr}));
        t.width_lo_expr = int_const(0);
    }
    return t;
}

void verilog_lowerer::lower_region(region &r, bool is_module)
{
    push_scope();
    for (const signal &s : r.signals) {
        declare(s.name, s.kind);
    }
    for (const localparam &p : r.localparams) {
        declare(p.name, p.kind, p.kind.array_depth > 0);
    }
    if (is_module) {
        for (function &f : m_.functions) {
            lower_function(f);
        }
    }
    for (localparam &p : r.localparams) {
        p.value = rewrite(p.value, &p.kind);
    }
    for (signal &s : r.signals) { // a starting value may be a constant at another width
        type word = s.kind;
        word.array_depth = 0;
        for (expr *&value : s.init_values) {
            value = rewrite(value, &word);
        }
    }
    if (is_module) {
        for (port &p : m_.ports) {
            // NOLINTNEXTLINE(*-const-cast): rewrite() copies what it changes
            p.init = p.init ? rewrite(const_cast<expr *>(p.init), &p.kind) : nullptr;
        }
    }
    std::vector<concurrent_assign> assigns;
    std::vector<generate *> generates(r.generates.begin(), r.generates.end());
    for (concurrent_assign &a : r.assigns) {
        if (is_whole_memory(a.target, a.index, a.field, a.target_expr)) {
            if (generate *loop = memory_generate(a)) {
                generates.push_back(loop);
            }
            continue;
        }
        std::optional<type> expected = lower_target(a);
        a.value = rewrite(a.value, expected ? &*expected : nullptr);
        assigns.push_back(a);
    }
    r.assigns = make_array<concurrent_assign>(arena_, assigns);
    r.generates = make_array<generate *>(arena_, generates);
    for (process &p : r.processes) {
        lower_process(p);
    }
    std::vector<signal> wires;
    std::vector<concurrent_assign> drivers;
    for (instance &inst : r.instances) {
        lower_instance(inst, wires, drivers);
    }
    if (!wires.empty()) {
        wires.insert(wires.begin(), r.signals.begin(), r.signals.end());
        r.signals = make_array<signal>(arena_, wires);
        assigns.insert(assigns.end(), drivers.begin(), drivers.end());
        r.assigns = make_array<concurrent_assign>(arena_, assigns);
    }
    for (generate *g : r.generates) {
        g->first = rewrite(g->first, nullptr);
        g->last = rewrite(g->last, nullptr);
        for (generate_arm &arm : g->arms) {
            arm.condition = rewrite(arm.condition, nullptr);
            arm_starts_.push_back(scopes_.size());
            arm_ids_.push_back(arm_count_++);
            arm_helpers_.emplace_back();
            push_scope();
            if (!g->genvar.empty()) {
                declare(g->genvar, int_type());
            }
            lower_region(arm.body, false);
            pop_scope();
            arm.body.functions = make_array<function>(arena_, arm_helpers_.back());
            arm_helpers_.pop_back();
            arm_ids_.pop_back();
            arm_starts_.pop_back();
        }
    }
    for (expr *&check : r.width_checks) {
        check = rewrite(check, nullptr);
    }
    for (signal &s : r.signals) {
        s.kind = flat(s.kind, s.name);
    }
    for (localparam &p : r.localparams) {
        if (p.kind.array_depth > 0) {
            p.kind = pack_array(p.kind);
        } else {
            p.kind = flat(p.kind, p.name);
        }
    }
    pop_scope();
}

namespace
{

void calls_in(const expr *e, std::unordered_set<std::string> &out)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::CALL) {
        out.insert(to_lower(e->text));
    }
    for_each_child(*e, [&](const expr &child) { calls_in(&child, out); });
}

void calls_in(std::span<stmt *const> body, std::unordered_set<std::string> &out)
{
    for_each_stmt(body, [&](const stmt &s) {
        for (const expr *e :
             {s.index, s.value, s.selector, s.loop_first_expr, s.loop_last_expr, s.target_expr}) {
            calls_in(e, out);
        }
        for (const if_branch &b : s.branches) {
            calls_in(b.condition, out);
        }
        for (const case_choice &c : s.cases) {
            for (const expr *value : c.values) {
                calls_in(value, out);
            }
        }
        for (const expr *arg : s.assert_args) {
            calls_in(arg, out);
        }
        for (const expr *arg : s.call_args) {
            calls_in(arg, out);
        }
    });
}

void calls_in(const region &r, std::unordered_set<std::string> &out)
{
    for (const signal &s : r.signals) {
        for (const expr *value : s.init_values) {
            calls_in(value, out);
        }
    }
    for (const localparam &p : r.localparams) {
        calls_in(p.value, out);
    }
    for (const concurrent_assign &a : r.assigns) {
        calls_in(a.value, out);
        calls_in(a.index, out);
        calls_in(a.target_expr, out);
    }
    for (const process &p : r.processes) {
        calls_in(p.body, out);
    }
    for (const instance &inst : r.instances) {
        for (const connection &c : inst.generics) {
            calls_in(c.actual, out);
        }
        for (const connection &c : inst.ports) {
            calls_in(c.actual, out);
        }
    }
    for (const generate *g : r.generates) {
        calls_in(g->first, out);
        calls_in(g->last, out);
        for (const generate_arm &arm : g->arms) {
            calls_in(arm.condition, out);
            calls_in(arm.body, out);
        }
    }
    for (const expr *check : r.width_checks) {
        calls_in(check, out);
    }
}

} // namespace

// Names of the string functions a message calls, in the order met.
void verilog_lowerer::string_calls(const expr *e, std::vector<std::string_view> &names) const
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::CALL && string_functions_.contains(to_lower(e->text))) {
        names.push_back(e->text);
    }
    for_each_child(*e, [&](const expr &child) { string_calls(&child, names); });
}

// Verilog has no string to build a message piece from, so the piece is cut from the message
// (its format spec and argument) and the assertion kept, with a warning.
void verilog_lowerer::strip_string_message(stmt &s)
{
    std::string format(s.assert_message);
    std::string out;
    std::vector<expr *> kept;
    std::vector<std::string_view> names;
    std::size_t arg = 0;
    std::size_t cut = 0;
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
            ++cut;
            continue;
        }
        out += spec;
        kept.push_back(piece);
    }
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
    s.assert_message = store(out);
    s.assert_args = hb::common::make_array<expr *>(arena_, kept);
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

// A package's functions arrive with every module that uses it. Verilog output keeps those the
// module reaches: the rest could use what Verilog lacks, and would only be noise.
void verilog_lowerer::drop_unused_functions()
{
    std::unordered_set<std::string> used;
    calls_in(m_, used);
    for (const expr *check : m_.elaboration_checks) {
        calls_in(check, used);
    }
    for (const generic &g : m_.generics) {
        calls_in(g.default_expr, used);
    }
    std::vector<bool> keep(m_.functions.size(), false);
    for (bool grew = true; grew;) {
        grew = false;
        for (std::size_t i = 0; i < m_.functions.size(); ++i) {
            if (!keep[i] && used.contains(to_lower(m_.functions[i].name))) {
                keep[i] = grew = true;
                calls_in(m_.functions[i].body, used);
            }
        }
    }
    std::vector<function> kept;
    std::vector<std::size_t> before(m_.functions.size() + 1, 0); // kept functions ahead of each
    for (std::size_t i = 0; i < m_.functions.size(); ++i) {
        before[i + 1] = before[i] + (keep[i] ? 1 : 0);
        if (keep[i]) {
            kept.push_back(m_.functions[i]);
        }
    }
    for (localparam &p : m_.localparams) {
        p.function_index = before[std::min(p.function_index, m_.functions.size())];
    }
    m_.functions = make_array<function>(arena_, kept);
}

namespace
{

std::string root_name(const expr *e, std::string_view fallback, bool is_exact)
{
    while (e && e->kind != expr_kind::NAME && e->a) {
        e = e->a;
    }
    std::string_view name = e && e->kind == expr_kind::NAME ? e->text : fallback;
    return is_exact ? std::string(name) : to_lower(name);
}

void assigned_in(const region &r, std::unordered_set<std::string> &out, bool is_exact)
{
    for (const process &p : r.processes) {
        for_each_stmt(p.body, [&](const stmt &s) {
            if (s.kind == stmt_kind::ASSIGN) {
                out.insert(root_name(s.target_expr, s.target, is_exact));
            }
        });
    }
    for (const generate *g : r.generates) {
        for (const generate_arm &arm : g->arms) {
            assigned_in(arm.body, out, is_exact);
        }
    }
}

} // namespace

// Verilog lets a signal be driven by a process or by assignments, not both. Where a vector that
// stands for a record is driven both ways, each assignment becomes a process of its own.
void verilog_lowerer::split_mixed_drivers(region &r,
                                          const std::unordered_set<std::string> &procedural)
{
    std::vector<concurrent_assign> assigns;
    std::vector<process> processes(r.processes.begin(), r.processes.end());
    for (const concurrent_assign &a : r.assigns) {
        if (!procedural.contains(root_name(a.target_expr, a.target, m_.is_case_sensitive))) {
            assigns.push_back(a);
            continue;
        }
        stmt *body = make_stmt(stmt_kind::ASSIGN);
        body->target = a.target;
        body->target_expr = a.target_expr;
        body->value = a.value;
        body->line = a.line;
        process p;
        p.kind = process_kind::COMB;
        p.body = make_array<stmt *>(arena_, std::vector<stmt *>{body});
        p.line = a.line;
        processes.push_back(p);
    }
    r.assigns = make_array<concurrent_assign>(arena_, assigns);
    r.processes = make_array<process>(arena_, processes);
    for (generate *g : r.generates) {
        for (generate_arm &arm : g->arms) {
            split_mixed_drivers(arm.body, procedural);
        }
    }
}

// Each enumeration literal the module uses becomes a localparam holding its encoding.
void verilog_lowerer::add_enum_literals()
{
    std::vector<localparam> all;
    for (const enum_literal &literal : literals_) {
        if (!literals_used_.contains(key(literal.name))) {
            continue;
        }
        localparam p;
        p.name = literal.name;
        p.kind = literal.kind;
        p.value = int_const(literal.value);
        all.push_back(p);
    }
    all.insert(all.end(), m_.localparams.begin(), m_.localparams.end());
    m_.localparams = make_array<localparam>(arena_, all);
}

// The cast functions go just before the first thing that calls one, which is after whatever
// their widths name; one nothing but the module's body calls goes last.
void verilog_lowerer::add_helpers()
{
    if (helpers_.empty()) {
        return;
    }
    struct item {
        bool is_function;
        std::size_t index; // into m_.localparams, or into `all`
    };
    std::vector<function> all(m_.functions.begin(), m_.functions.end());
    std::size_t own = all.size();
    all.insert(all.end(), helpers_.begin(), helpers_.end());
    std::vector<item> order;
    for (std::size_t f = 0; f <= own; ++f) {
        for (std::size_t p = 0; p < m_.localparams.size(); ++p) {
            if (m_.localparams[p].function_index == f) {
                order.push_back({false, p});
            }
        }
        if (f < own) {
            order.push_back({true, f});
        }
    }
    auto calls = [&](const item &it) {
        std::unordered_set<std::string> names;
        if (it.is_function) {
            calls_in(all[it.index].body, names);
        } else {
            calls_in(m_.localparams[it.index].value, names);
        }
        return names;
    };
    for (std::size_t h = own; h < all.size(); ++h) {
        std::string name = to_lower(all[h].name);
        auto first = std::find_if(order.begin(), order.end(),
                                  [&](const item &it) { return calls(it).contains(name); });
        order.insert(first, item{true, h});
    }
    std::vector<function> functions;
    for (const item &it : order) {
        if (it.is_function) {
            functions.push_back(all[it.index]);
        } else {
            m_.localparams[it.index].function_index = functions.size();
        }
    }
    m_.functions = make_array<function>(arena_, functions);
    std::vector<localparam> sorted(m_.localparams.begin(), m_.localparams.end());
    std::stable_sort(sorted.begin(), sorted.end(), [](const localparam &a, const localparam &b) {
        return a.function_index < b.function_index;
    });
    m_.localparams = make_array<localparam>(arena_, sorted);
}

std::vector<std::string> verilog_lowerer::run(std::span<const type_package *const> packages)
{
    collect_types(packages);
    for (const function &f : m_.functions) {
        if (f.return_type.is_string) {
            string_functions_.insert(to_lower(f.name));
        }
    }
    strip_string_messages(m_);
    for (function &f : m_.functions) {
        strip_string_messages(f.body);
    }
    drop_unused_functions();
    assigned_in(m_, procedural_, m_.is_case_sensitive);
    push_scope();
    for (const generic &g : m_.generics) {
        type kind = int_type();
        if (g.is_boolean) {
            kind = type{};
        } else if (g.is_string) {
            kind = type{};
            kind.is_string = true;
        } else if (g.is_typed) {
            kind = g.kind;
        }
        declare(g.name, kind);
    }
    for (const port &p : m_.ports) {
        bool array = p.kind.array_depth > 0;
        declare(p.name, p.kind, array && options_.arrays != array_ports::ERROR);
        if (p.dir == port_dir::INOUT && splits_port(p.kind)) {
            std::vector<port_leaf> leaves = port_leaves(p.kind, std::string(p.name));
            for (const port_leaf &leaf : leaves) {
                declare(leaf.name, leaf.kind);
            }
            split_inout_[key(p.name)] = std::move(leaves);
        }
        if (array && options_.arrays == array_ports::ERROR) {
            fail(std::format("port '{}' is an array, which Verilog output cannot have; "
                             "'--opt array-port=flatten' makes it one vector and "
                             "'--opt array-port=split' one port per element",
                             p.name));
        }
    }
    for (function &f : m_.functions) {
        if (f.params.empty()) { // Verilog-2005 wants every function to take something
            param unused;
            unused.name = "hb_unused";
            f.params = make_array<param>(arena_, std::vector<param>{unused});
            padded_.insert(key(f.name));
        }
        functions_[key(f.name)] = &f;
    }
    lower_region(m_, true);
    for (expr *&check : m_.elaboration_checks) {
        check = rewrite(check, nullptr);
    }
    lower_ports();
    pop_scope();
    std::unordered_set<std::string> procedural;
    assigned_in(m_, procedural, m_.is_case_sensitive);
    split_mixed_drivers(m_, procedural);
    add_helpers();
    add_enum_literals();
    m_.enum_types = {};
    m_.record_types = {};
    m_.imports = {};
    return errors_;
}

} // namespace hb::ir
