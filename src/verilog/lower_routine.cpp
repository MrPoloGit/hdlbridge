// lower_routine.cpp - tasks become procedures (or are inlined), functions VHDL functions.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/lowerer.hpp"

#include <algorithm>
#include <format>

#include "verilog/process_analysis.hpp"

namespace hb::verilog
{

namespace
{

constexpr int max_call_depth = 16;

bool mentions(const expr *e, std::string_view name)
{
    if (!e) {
        return false;
    }
    if (e->kind == expr_kind::NAME && e->text == name) {
        return true;
    }
    return mentions(e->a, name) || mentions(e->b, name) || mentions(e->c, name) ||
           std::any_of(e->args.begin(), e->args.end(),
                       [&](const expr *arg) { return mentions(arg, name); });
}

// Whether any expression in `s` names `name`.
bool mentions(const stmt *s, std::string_view name)
{
    if (!s) {
        return false;
    }
    bool in_expressions = mentions(s->target, name) || mentions(s->value, name) ||
                          std::any_of(s->args.begin(), s->args.end(),
                                      [&](const expr *arg) { return mentions(arg, name); });
    bool in_statements = std::any_of(s->body.begin(), s->body.end(),
                                     [&](const stmt *inner) { return mentions(inner, name); });
    bool in_items = std::any_of(s->items.begin(), s->items.end(), [&](const case_item &item) {
        return mentions(item.body, name) ||
               std::any_of(item.values.begin(), item.values.end(),
                           [&](const expr *value) { return mentions(value, name); });
    });
    return in_expressions || in_statements || in_items || mentions(s->start, name) ||
           mentions(s->step, name) || mentions(s->then_body, name) || mentions(s->else_body, name);
}

} // namespace

void lowerer::collect_routines(std::span<const item> items)
{
    for (const item &it : items) {
        if (it.kind == item_kind::GENVAR && !find(it.name)) {
            if (symbol *genvar = declare(it.name, it.loc, symbol_kind::VARIABLE)) {
                genvar->is_loop_counter = true;
                genvar->width = constant_amount(32);
            }
        }
        if (it.kind == item_kind::ROUTINE) {
            if (!routines_.emplace(it.sub->name, it.sub).second || find(it.sub->name)) {
                error(it.loc, std::format("'{}' is declared more than once", it.sub->name));
            }
            taken_.insert(std::string(it.sub->name));
        }
        for (const generate_block *block : {it.then_block, it.else_block}) {
            if (block) {
                collect_routines(block->items);
            }
        }
    }
}

// A variable standing for an argument, local or result while its body is lowered.
symbol lowerer::temporary(std::string_view base, const decl &d)
{
    symbol s;
    s.kind = symbol_kind::VARIABLE;
    s.loc = d.loc;
    s.is_signed = d.is_signed;
    s.is_temporary = true;
    declare_range(s, d);
    s.name = unique_name(base);
    if (s.is_memory) {
        error(d.loc, "a memory can't be declared in a task or function");
    }
    return s;
}

// A variable only a 'for' counted with is VHDL's loop parameter, not a declaration.
void lowerer::drop_unused_counters(std::vector<hb::ir::signal> &locals,
                                   const std::vector<std::string_view> &counters)
{
    std::erase_if(locals, [&](const hb::ir::signal &local) {
        return std::find(counters.begin(), counters.end(), local.name) != counters.end();
    });
}

void lowerer::lower_task(const stmt &s, std::vector<hb::ir::stmt *> &out, process_use &use)
{
    auto found = routines_.find(s.name);
    if (found == routines_.end() || found->second->is_function) {
        error(s.loc, std::format("no task named '{}' is declared", s.name));
        return;
    }
    const routine &task = *found->second;
    if (s.args.size() != task.ports.size()) {
        error(s.loc, std::format("task '{}' takes {} argument(s)", s.name, task.ports.size()));
        return;
    }
    if (options_.tasks == task_style::ERROR) {
        error(s.loc, "--opt task=error: tasks aren't allowed");
        return;
    }
    if (++call_depth_ > max_call_depth) {
        error(s.loc, std::format("task '{}' calls itself", s.name));
    } else if (options_.tasks == task_style::INLINE || needs_inlining(task)) {
        inline_task(s, task, out, use);
    } else {
        call_task(s, task, out, use);
    }
    --call_depth_;
}

// A procedure can't see the counter of a VHDL loop around the call, so such a task is inlined.
bool lowerer::needs_inlining(const routine &task)
{
    // The procedures use a block's variables, which a task declared in the module can't see.
    if (options_.keeps_verilog) {
        return true;
    }
    return std::any_of(symbols_.begin(), symbols_.end(), [&](const auto &entry) {
        return entry.second.is_vhdl_index && mentions(task.body, entry.first);
    });
}

// The body with `formals` and fresh locals standing for the task's own names.
void lowerer::lower_task_body(const routine &task, const std::vector<symbol> &formals,
                              std::vector<hb::ir::stmt *> &out, process_use &use)
{
    binding names(symbols_);
    for (std::size_t i = 0; i < task.ports.size(); ++i) {
        names.bind(task.ports[i]->name, formals[i]);
    }
    for (const decl *local : task.locals) {
        symbol &made = names.bind(local->name,
                                  temporary(std::format("{}_{}", task.name, local->name), *local));
        process_locals_.push_back(signal_of(made));
    }
    if (task.body) {
        lower_statement(*task.body, out, use);
    }
    std::vector<std::string_view> counters;
    for (const decl *local : task.locals) {
        const symbol &made = *find(local->name);
        if (made.is_loop_counter && !made.is_used) {
            counters.push_back(made.name);
        }
    }
    drop_unused_counters(process_locals_, counters);
}

// Gives the actual argument of an 'output' or 'inout' the value its variable came back with.
void lowerer::copy_result(const stmt &s, std::size_t index, const symbol &from,
                          std::vector<hb::ir::stmt *> &out, process_use &use)
{
    target to;
    if (!lower_target(*s.args[index], to)) {
        return;
    }
    if (!to.signal->is_temporary) {
        use.blocking.insert(to.signal->name);
    }
    hb::ir::expr *value = node(hb::ir::expr_kind::NAME, from.width, from.is_signed);
    value->text = from.name;
    value = is_larger(to.width, from.width, s.loc) ? coerce(value, to.width, from.is_signed)
                                                   : truncate(value, to.width);
    out.push_back(assignment(to, value, s.loc));
}

// '--opt task=inline': the body where the call is, its arguments as variables.
void lowerer::inline_task(const stmt &s, const routine &task, std::vector<hb::ir::stmt *> &out,
                          process_use &use)
{
    std::vector<symbol> formals;
    for (const decl *port : task.ports) {
        formals.push_back(temporary(std::format("{}_{}", task.name, port->name), *port));
    }
    for (std::size_t i = 0; i < task.ports.size(); ++i) {
        process_locals_.push_back(signal_of(formals[i]));
        if (task.ports[i]->dir != direction::OUTPUT) { // read where the call is made
            target to{&formals[i], nullptr, formals[i].width};
            out.push_back(assignment(to, assigned_value(*s.args[i], to.width), s.loc));
        }
    }
    lower_task_body(task, formals, out, use);
    for (std::size_t i = 0; i < task.ports.size(); ++i) {
        if (task.ports[i]->dir != direction::INPUT) {
            copy_result(s, i, formals[i], out, use);
        }
    }
}

// The task as a procedure of the process being lowered, made at its first call there.
hb::ir::procedure *lowerer::lower_procedure(const routine &task, process_use &use)
{
    if (auto done = procedures_.find(task.name); done != procedures_.end()) {
        return done->second;
    }
    std::vector<hb::ir::signal> outer_locals;
    outer_locals.swap(process_locals_);
    std::vector<symbol> formals;
    for (const decl *port : task.ports) {
        formals.push_back(temporary(std::format("{}_{}", task.name, port->name), *port));
    }
    std::vector<hb::ir::stmt *> body;
    lower_task_body(task, formals, body, use);
    std::vector<hb::ir::param> params;
    for (std::size_t i = 0; i < task.ports.size(); ++i) {
        std::string_view name = formals[i].name;
        hb::ir::param p{name, ir_type(formals[i])};
        if (task.ports[i]->dir == direction::INPUT) {
            // Verilog lets a body change its own input, which a VHDL constant can't be.
            p.dir = is_assigned_in(body, name) ? hb::ir::port_dir::INOUT : hb::ir::port_dir::INPUT;
        } else {
            access_order order = accesses(body, name);
            bool is_output_only = task.ports[i]->dir == direction::OUTPUT &&
                                  order.is_always_assigned && !order.reads_before_assigned;
            p.dir = is_output_only ? hb::ir::port_dir::OUTPUT : hb::ir::port_dir::INOUT;
        }
        params.push_back(p);
    }
    auto *made = arena_.make<hb::ir::procedure>();
    made->name = task.name;
    made->params = hb::common::make_array<hb::ir::param>(arena_, params);
    made->locals = hb::common::make_array<hb::ir::signal>(arena_, process_locals_);
    made->body = hb::common::make_array<hb::ir::stmt *>(arena_, body);
    process_locals_.swap(outer_locals);
    process_procedures_.push_back(made);
    return procedures_[task.name] = made;
}

// Inputs are passed as values. Outputs come back in a variable, which is then assigned as
// Verilog assigns the argument.
void lowerer::call_task(const stmt &s, const routine &task, std::vector<hb::ir::stmt *> &out,
                        process_use &use)
{
    hb::ir::procedure *made = lower_procedure(task, use);
    std::vector<hb::ir::expr *> args;
    std::vector<std::pair<std::size_t, symbol>> results;
    for (std::size_t i = 0; i < task.ports.size(); ++i) {
        const decl &port = *task.ports[i];
        symbol formal;
        declare_range(formal, port);
        hb::ir::expr *value = nullptr;
        if (port.dir != direction::OUTPUT) {
            value = assigned_value(*s.args[i], formal.width);
        }
        // A signal the body writes is copied first: VHDL may pass a vector by reference.
        bool is_by_value =
            made->params[i].dir == hb::ir::port_dir::INPUT &&
            (value->kind != hb::ir::expr_kind::NAME || !is_assigned_in(made->body, value->text));
        if (is_by_value) {
            args.push_back(value);
            continue;
        }
        symbol variable = temporary(std::format("{}_{}_arg", task.name, port.name), *task.ports[i]);
        process_locals_.push_back(signal_of(variable));
        if (value) {
            target to{&variable, nullptr, variable.width};
            out.push_back(assignment(to, value, s.loc));
        }
        hb::ir::expr *name = node(hb::ir::expr_kind::NAME, variable.width, variable.is_signed);
        name->text = variable.name;
        args.push_back(name);
        if (port.dir != direction::INPUT) {
            results.emplace_back(i, variable);
        }
    }
    auto *call = arena_.make<hb::ir::stmt>();
    call->kind = hb::ir::stmt_kind::PROCEDURE_CALL;
    call->called = made;
    call->target = made->name;
    call->call_args = hb::common::make_array<hb::ir::expr *>(arena_, args);
    call->body = made->body;
    call->line = line_of(s.loc);
    out.push_back(call);
    for (const auto &[index, variable] : results) {
        copy_result(s, index, variable, out, use);
    }
}

expression_type lowerer::return_type(const routine &r)
{
    symbol s;
    declare_range(s, *r.result);
    return {s.width, r.result->is_signed};
}

void lowerer::lower_function_body(const routine &r, std::vector<hb::ir::stmt *> &body)
{
    process_use use;
    if (r.body) {
        lower_statement(*r.body, body, use);
    }
    std::vector<std::string_view> counters;
    for (const decl *local : r.locals) {
        const symbol &made = *find(local->name);
        if (made.is_loop_counter && !made.is_used) {
            counters.push_back(made.name);
        }
    }
    drop_unused_counters(process_locals_, counters);
    if (!use.blocking.empty() || !use.nonblocking.empty()) {
        error(r.loc, std::format("function '{}' assigns a signal of the module", r.name));
    }
}

// The body is lowered like a process's, and every module signal it reads becomes one more
// argument: then VHDL's 'process (all)' sees those reads where the function is called.
const hb::ir::function *lowerer::lower_function(std::string_view name, location loc)
{
    if (auto done = lowered_functions_.find(name); done != lowered_functions_.end()) {
        return &done->second;
    }
    const routine &r = *routines_.at(name);
    if (++call_depth_ > max_call_depth) {
        error(loc, std::format("function '{}' calls itself", name));
        --call_depth_;
        return nullptr;
    }
    std::vector<hb::ir::signal> outer_locals;
    outer_locals.swap(process_locals_);
    bool was_clocked = is_clocked_;
    is_clocked_ = false; // a function is combinational wherever it is called from
    binding names(symbols_);
    std::vector<hb::ir::param> params;
    for (const decl *port : r.ports) {
        if (port->dir != direction::INPUT) {
            error(port->loc, "a function's arguments are all inputs");
        }
        symbol &made = names.bind(port->name, temporary(port->name, *port));
        params.push_back({made.name, ir_type(made)});
    }
    symbol &result = names.bind(r.name, temporary(std::format("{}_result", r.name), *r.result));
    process_locals_.push_back(signal_of(result));
    for (const decl *local : r.locals) {
        symbol &made = names.bind(local->name, temporary(local->name, *local));
        process_locals_.push_back(signal_of(made));
    }
    // VHDL declares the function outside any generate block, where its constants aren't known.
    bool outer_expands = std::exchange(expands_, expands_ || !options_.keeps_verilog);
    std::vector<hb::ir::stmt *> body;
    expression_type result_type{result.width, result.is_signed};
    const expression_type *outer_result = std::exchange(result_, &result_type);
    lower_function_body(r, body);
    expands_ = outer_expands;
    result_ = outer_result;
    // One that only ever uses 'return' never needs the variable of its own name.
    if (!body.empty() && body.back()->kind == hb::ir::stmt_kind::RETURN_STMT &&
        !is_assigned_in(body, result.name)) {
        std::erase_if(process_locals_,
                      [&](const hb::ir::signal &s) { return s.name == result.name; });
    }
    hb::ir::function made;
    made.name = r.name;
    made.return_type = ir_type(result);
    lift_signals(r, body, params);
    // Unless the body ends in 'return', what it assigned to its own name is the result.
    if (body.empty() || body.back()->kind != hb::ir::stmt_kind::RETURN_STMT) {
        auto *done = arena_.make<hb::ir::stmt>();
        done->kind = hb::ir::stmt_kind::RETURN_STMT;
        done->value = node(hb::ir::expr_kind::NAME, result.width, result.is_signed);
        done->value->text = result.name;
        body.push_back(done);
    }
    made.params = hb::common::make_array<hb::ir::param>(arena_, params);
    made.locals = hb::common::make_array<hb::ir::signal>(arena_, process_locals_);
    made.body = hb::common::make_array<hb::ir::stmt *>(arena_, body);
    process_locals_.swap(outer_locals);
    is_clocked_ = was_clocked;
    --call_depth_;
    functions_.push_back(made);
    return &(lowered_functions_[r.name] = made);
}

// Adds a parameter, under the signal's own name, for each module signal `body` reads.
void lowerer::lift_signals(const routine &r, std::span<hb::ir::stmt *const> body,
                           std::vector<hb::ir::param> &params)
{
    std::vector<std::string_view> &lifted = lifted_[r.name];
    for (std::string_view read : read_signals(body)) {
        for (std::string_view declared : declared_) {
            const symbol *s = find(declared);
            if (!s || s->name != read || s->is_constant() || s->is_temporary) {
                continue;
            }
            if (s->is_memory) {
                error(s->loc, std::format("a function can't read the memory '{}' yet", read));
            }
            params.push_back({s->name, ir_type(*s), hb::ir::port_dir::INPUT, true});
            lifted.push_back(s->name);
        }
    }
    for (std::string_view signal : lifted) {
        if (options_.keeps_verilog) {
            break; // the Verilog output does what the source did
        }
        warn(r.loc,
             std::format("function '{}' reads '{}', which isn't an argument: a Verilog "
                         "simulation may not update its callers when only that changes, where "
                         "synthesis and the VHDL do",
                         r.name, signal),
             "SENSITIVITY");
    }
}

hb::ir::expr *lowerer::lower_call(const expr &e)
{
    auto found = routines_.find(e.text);
    if (found == routines_.end() || !found->second->is_function) {
        self_type(e); // reports why
        return literal("0", constant_amount(1));
    }
    const routine &r = *found->second;
    const hb::ir::function *function = lower_function(r.name, e.loc);
    if (!function || e.args.size() != r.ports.size()) {
        if (function) {
            error(e.loc, std::format("function '{}' takes {} argument(s)", r.name, r.ports.size()));
        }
        return literal("0", constant_amount(1));
    }
    std::vector<hb::ir::expr *> args;
    for (std::size_t i = 0; i < e.args.size(); ++i) {
        symbol formal;
        declare_range(formal, *r.ports[i]);
        args.push_back(assigned_value(*e.args[i], formal.width));
    }
    for (std::string_view signal : lifted_[r.name]) {
        const symbol *s = find(signal);
        if (!s) {
            error(e.loc, std::format("'{}', which function '{}' reads, isn't visible here", signal,
                                     r.name));
            break;
        }
        hb::ir::expr *name = node(hb::ir::expr_kind::NAME, s->width, s->is_signed);
        name->text = signal;
        args.push_back(name);
    }
    expression_type type = return_type(r);
    hb::ir::expr *call = node(hb::ir::expr_kind::CALL, type.width, type.is_signed);
    call->text = function->name;
    call->args = hb::common::make_array<hb::ir::expr *>(arena_, args);
    return call;
}

} // namespace hb::verilog
