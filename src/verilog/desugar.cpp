// desugar.cpp - SystemVerilog items, declarations and names, rewritten as plain Verilog.
// SPDX-License-Identifier: Apache-2.0
#include "verilog/desugarer.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace hb::verilog
{

namespace
{

// The name a target's selects and members start from.
std::string_view root_name(const expr *e)
{
    while (e && e->kind != expr_kind::NAME) {
        e = e->a;
    }
    return e ? e->text : std::string_view{};
}

bool declares_member(const item &it, std::string_view name)
{
    if (it.kind != item_kind::TYPEDEF || it.type->kind != type_kind::ENUM) {
        return false;
    }
    return std::ranges::any_of(it.type->members,
                               [&](const enum_member &m) { return m.name == name; });
}

bool declares(const item &it, std::string_view name)
{
    if (it.kind == item_kind::TYPEDEF) {
        return it.name == name || declares_member(it, name);
    }
    if (it.kind == item_kind::PARAMETER) {
        return it.param->name == name;
    }
    return it.kind == item_kind::ROUTINE && it.sub->name == name;
}

} // namespace

desugarer::desugarer(const std::vector<package_decl *> &packages, hb::common::arena &arena,
                     hb::common::diagnostic_engine &diagnostics, bool flatten_ports)
    : packages_(packages), arena_(arena), diagnostics_(diagnostics), flatten_ports_(flatten_ports)
{
}

void desugarer::error(location loc, std::string message)
{
    diagnostics_.report(hb::common::severity::ERROR, {std::string(loc.file), loc.line, loc.column},
                        std::move(message));
}

std::string_view desugarer::keep(const std::string &text)
{
    char *copy = arena_.allocate_bytes(text.size(), 1);
    std::ranges::copy(text, copy);
    return {copy, text.size()};
}

void desugarer::add_name(std::string_view name, const entry &e, location loc)
{
    auto [found, added] = scopes_.back().names.emplace(name, e);
    if (!added && (found->second.is_type || e.is_type)) {
        error(loc, std::format("'{}' is declared more than once", name));
    }
    found->second = e;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): as declared
const entry *desugarer::find(std::string_view name, std::string_view package, location loc)
{
    auto look_in = [&](std::string_view wanted) -> const entry * {
        auto found = std::ranges::find_if(packages_,
                                          [&](const package_decl *p) { return p->name == wanted; });
        if (found == packages_.end()) {
            error(loc, std::format("no package named '{}' is among the inputs", wanted));
            return nullptr;
        }
        return from_package(**found, name, loc);
    };
    if (!package.empty()) {
        return look_in(package);
    }
    for (std::size_t i = scopes_.size(); i-- > 0;) {
        if (auto found = scopes_[i].names.find(name); found != scopes_[i].names.end()) {
            return &found->second;
        }
        if (auto named = scopes_[i].imported.find(name); named != scopes_[i].imported.end()) {
            return look_in(named->second);
        }
        for (std::string_view whole : scopes_[i].imports) {
            auto found = std::ranges::find_if(
                packages_, [&](const package_decl *p) { return p->name == whole; });
            bool has_it = found != packages_.end() &&
                          std::ranges::any_of((*found)->items,
                                              [&](const item &it) { return declares(it, name); });
            if (has_it) {
                return from_package(**found, name, loc);
            }
        }
    }
    return nullptr;
}

// Adds the package's item to the module the first time it is used, and what that item uses.
const entry *desugarer::from_package(const package_decl &package, std::string_view name,
                                     location loc)
{
    scope &home = loaded_[package.name];
    if (auto found = home.names.find(name); found != home.names.end()) {
        return &found->second;
    }
    auto wanted =
        std::ranges::find_if(package.items, [&](const item &it) { return declares(it, name); });
    if (wanted == package.items.end()) {
        error(loc, std::format("package '{}' has nothing named '{}'", package.name, name));
        return nullptr;
    }
    std::string key = std::format("{}::{}", package.name, name);
    if (!loading_.insert(key).second) {
        error(loc, std::format("'{}' is defined in terms of itself", key));
        return nullptr;
    }
    // Inside a package, names are the package's own, whatever the module calls its things.
    std::vector<scope> outer;
    outer.swap(scopes_);
    bool was_inlining = std::exchange(inlines_constants_, false);
    const type_info *outer_return = std::exchange(return_type_, nullptr);
    scopes_.push_back(home);
    scopes_.back().imports.push_back(package.name); // its own other items
    for (const item &it : package.items) {
        if (it.kind == item_kind::IMPORT) {
            import_item(it);
        }
    }
    std::vector<item> made;
    one_item(*wanted, made);
    std::string_view renamed = rename_if_taken(package.name, made);
    if (!renamed.empty()) {
        scopes_.front().names[name].renamed = renamed;
    }
    imported_.insert(imported_.end(), made.begin(), made.end());
    scope &filled = loaded_[package.name];
    for (const auto &[declared, value] : scopes_.front().names) {
        filled.names.insert_or_assign(declared, value);
    }
    scopes_.swap(outer);
    return_type_ = outer_return;
    inlines_constants_ = was_inlining;
    loading_.erase(key);
    auto found = filled.names.find(name);
    return found == filled.names.end() ? nullptr : &found->second;
}

void desugarer::collect_names(std::span<const item> in)
{
    for (const item &it : in) {
        if (it.kind == item_kind::DECL) {
            own_names_.insert(it.declaration->name);
        } else if (it.kind == item_kind::PARAMETER) {
            own_names_.insert(it.param->name);
        } else if (it.kind == item_kind::ROUTINE) {
            own_names_.insert(it.sub->name);
        }
        for (const generate_block *inner : {it.then_block, it.else_block}) {
            if (inner) {
                collect_names(inner->items);
            }
        }
    }
}

// Two packages, or a package and the module, may use one name: the later one added gets
// 'package_name'. Returns the new name, or nothing.
std::string_view desugarer::rename_if_taken(std::string_view package, std::vector<item> &made)
{
    std::string_view renamed;
    for (item &it : made) {
        std::string_view *name = nullptr;
        if (it.kind == item_kind::PARAMETER) {
            name = &it.param->name;
        } else if (it.kind == item_kind::ROUTINE) {
            name = &it.sub->name;
        }
        if (!name || own_names_.insert(*name).second) {
            continue;
        }
        renamed = keep(std::format("{}_{}", package, *name));
        own_names_.insert(renamed);
        if (it.kind == item_kind::ROUTINE && it.sub->result) {
            it.sub->result->name = renamed;
        }
        *name = renamed;
    }
    return renamed;
}

void desugarer::find_drivers(const stmt *s)
{
    if (!s) {
        return;
    }
    if (s->kind == stmt_kind::ASSIGN) {
        std::vector<const expr *> targets = {s->target};
        while (!targets.empty()) {
            const expr *at = targets.back();
            targets.pop_back();
            if (at->kind == expr_kind::CONCAT) {
                targets.insert(targets.end(), at->args.begin(), at->args.end());
            } else {
                procedural_.insert(root_name(at));
            }
        }
    }
    if (s->kind == stmt_kind::SYSTEM_TASK && s->name.starts_with("readmem") && s->args.size() > 1) {
        procedural_.insert(root_name(s->args[1]));
    }
    for (const stmt *child : {s->start, s->step, s->then_body, s->else_body}) {
        find_drivers(child);
    }
    for (const stmt *child : s->body) {
        find_drivers(child);
    }
    for (const case_item &choice : s->items) {
        find_drivers(choice.body);
    }
}

// The signals some process assigns: those are 'reg', every other 'logic' is a 'wire'.
void desugarer::find_drivers(std::span<const item> in)
{
    for (const item &it : in) {
        if (it.kind == item_kind::ALWAYS || it.kind == item_kind::INITIAL) {
            find_drivers(it.body);
        }
        if (it.kind == item_kind::DECL && it.declaration->init &&
            it.declaration->kind != net_kind::WIRE) {
            procedural_.insert(it.declaration->name);
        }
        for (const generate_block *inner : {it.then_block, it.else_block}) {
            if (!inner) {
                continue;
            }
            std::set<std::string_view> before = procedural_;
            find_drivers(inner->items);
            for (const item &own : inner->items) {
                if (own.kind == item_kind::DECL && !before.contains(own.declaration->name)) {
                    procedural_.erase(own.declaration->name);
                }
            }
        }
    }
}

// Names used on their own, not just a word at a time: an array among them can't be a memory.
void desugarer::find_whole_uses(const expr *e)
{
    if (!e) {
        return;
    }
    if (e->kind == expr_kind::NAME) {
        whole_.insert(e->text);
    }
    bool is_word = e->kind == expr_kind::BIT_SELECT && e->a->kind == expr_kind::NAME;
    for (const expr *child : {is_word ? nullptr : e->a, e->b, e->c}) {
        find_whole_uses(child);
    }
    for (const expr *child : e->args) {
        find_whole_uses(child);
    }
}

void desugarer::find_whole_uses(const stmt *s)
{
    if (!s || (s->kind == stmt_kind::SYSTEM_TASK && s->name.starts_with("readmem"))) {
        return;
    }
    find_whole_uses(s->target);
    find_whole_uses(s->value);
    for (const expr *arg : s->args) {
        find_whole_uses(arg);
    }
    for (const stmt *child : {s->start, s->step, s->then_body, s->else_body}) {
        find_whole_uses(child);
    }
    for (const stmt *child : s->body) {
        find_whole_uses(child);
    }
    for (const case_item &choice : s->items) {
        for (const expr *wanted : choice.values) {
            find_whole_uses(wanted);
        }
        find_whole_uses(choice.body);
    }
}

void desugarer::find_whole_uses(std::span<const item> in)
{
    for (const item &it : in) {
        find_whole_uses(it.target);
        find_whole_uses(it.value);
        find_whole_uses(it.body);
        if (it.kind == item_kind::INSTANCE) {
            for (const connection &c : it.inst->ports) {
                find_whole_uses(c.value);
                // '.name' on its own is a use of 'name', written by the parser as such
            }
        }
        if (it.kind == item_kind::DECL) {
            find_whole_uses(it.declaration->init);
        }
        if (it.kind == item_kind::ROUTINE) {
            find_whole_uses(it.sub->body);
        }
        for (const generate_block *inner : {it.then_block, it.else_block}) {
            if (inner) {
                find_whole_uses(inner->items);
            }
        }
    }
}

void desugarer::import_item(const item &it)
{
    if (it.member == "*") {
        scopes_.back().imports.push_back(it.name);
    } else {
        scopes_.back().imported[it.member] = it.name;
    }
}

void desugarer::items(std::span<const item> in, std::vector<item> &out)
{
    for (const item &it : in) {
        one_item(it, out);
    }
}

decl *desugarer::plain_declaration(const decl &d)
{
    auto *made = arena_.make<decl>(d);
    bool is_memory = d.unpacked.msb != nullptr;
    // An unpacked array that is a port, or is ever used whole, has no Verilog-2005 form: it is
    // packed into one vector, its left element the most significant. Others stay memories.
    bool is_packed = is_memory && (d.dir != direction::NONE || whole_.contains(d.name));
    if (is_packed && d.dir != direction::NONE && !flatten_ports_) {
        error(d.loc, std::format("port '{}' is an unpacked array, which isn't kept as one; "
                                 "'--opt array-port=flatten' makes it one vector",
                                 d.name));
    }
    const type_info *type = nullptr;
    if (d.type) {
        type = type_of_ref(*d.type);
        type = is_packed && type ? packed_array(type, d.unpacked) : type;
        made->type = nullptr;
        made->is_signed = type && type->is_signed;
        made->packed = {};
        is_memory = is_memory && !is_packed;
        bool is_integer = type && type->is_integer && type->is_signed;
        if (type && !is_integer && (type->msb || type->width)) {
            made->packed = declared_range(*type, d.loc);
        }
        bool is_assigned = procedural_.contains(d.name);
        if (is_integer) {
            made->kind = net_kind::INTEGER;
        } else if (d.dir != direction::INPUT && d.dir != direction::INOUT) {
            if (is_assigned) {
                made->kind = net_kind::REG;
            } else {
                made->kind = d.dir == direction::NONE ? net_kind::WIRE : net_kind::NONE;
            }
        } else if (made->kind == net_kind::REG) {
            made->kind = net_kind::NONE;
        }
    } else {
        made->packed = {value(d.packed.msb), value(d.packed.lsb)};
    }
    made->unpacked = is_memory ? range{value(d.unpacked.msb), value(d.unpacked.lsb)} : range{};
    add_name(d.name, {type, nullptr, nullptr, false, is_memory}, d.loc);
    made->init = d.init ? value(d.init, type) : nullptr;
    return made;
}

void desugarer::declaration(const item &it, std::vector<item> &out)
{
    item made = it;
    made.declaration = plain_declaration(*it.declaration);
    out.push_back(made);
}

void desugarer::parameter_item(const item &it, std::vector<item> &out)
{
    const parameter &p = *it.param;
    auto *made = arena_.make<parameter>(p);
    const type_info *type = p.type ? type_of_ref(*p.type) : nullptr;
    made->type = nullptr;
    made->unpacked = {};
    if (p.unpacked.msb) {
        if (!type) {
            error(p.loc, std::format("the array '{}' needs a type", p.name));
            return;
        }
        // Verilog-2005 has no array constants: the words are packed into one vector.
        type = packed_array(type, p.unpacked);
    }
    if (type) {
        bool is_integer = type->is_integer && type->is_signed;
        made->is_integer = is_integer;
        made->is_signed = type->is_signed;
        made->packed = is_integer ? range{} : declared_range(*type, p.loc);
    } else {
        made->packed = {value(p.packed.msb), value(p.packed.lsb)};
    }
    // A parameter's default is written in the header, before any 'localparam' is declared.
    bool outer = std::exchange(inlines_constants_, inlines_constants_ || !p.is_local);
    made->value = value(p.value, type);
    inlines_constants_ = outer;
    // One bit has no range, so that it stays a 'std_logic'; the cast says how wide the value is.
    if (type && !made->is_integer && !made->packed.msb) {
        auto *cut = arena_.make<expr>();
        cut->kind = expr_kind::CAST;
        cut->loc = p.loc;
        cut->a = number(1, p.loc);
        cut->b = made->value;
        cut->is_sized = true;
        made->value = cut;
    }
    add_name(p.name, {type, p.is_local ? made->value : nullptr}, p.loc);
    item replaced = it;
    replaced.param = made;
    out.push_back(replaced);
}

void desugarer::typedef_item(const item &it, std::vector<item> &out)
{
    const type_info *type = it.type->kind == type_kind::ENUM && it.type->dims.empty()
                                ? enum_type(*it.type, &out)
                                : type_of_ref(*it.type);
    add_name(it.name, {type, nullptr, nullptr, true, false}, it.loc);
}

generate_block *desugarer::block(const generate_block *in)
{
    if (!in) {
        return nullptr;
    }
    auto *made = arena_.make<generate_block>(*in);
    // A name declared here is 'reg' if this block assigns it, whatever another block does
    // with its own signal of the same name.
    std::set<std::string_view> outer = procedural_;
    for (const item &it : in->items) {
        if (it.kind == item_kind::DECL) {
            procedural_.erase(it.declaration->name);
        }
    }
    find_drivers(in->items);
    scopes_.emplace_back();
    std::vector<item> out;
    items(in->items, out);
    scopes_.pop_back();
    procedural_ = std::move(outer);
    made->items = hb::common::make_array<item>(arena_, out);
    return made;
}

routine *desugarer::subroutine(const routine &in)
{
    auto *made = arena_.make<routine>(in);
    const type_info *result = nullptr;
    if (in.result && in.result->type) {
        result = type_of_ref(*in.result->type);
    }
    add_name(in.name, {result, nullptr, &in}, in.loc);
    scopes_.emplace_back();
    const type_info *outer_return = std::exchange(return_type_, result);
    std::set<std::string_view> outer_procedural = procedural_;
    find_drivers(in.body);
    procedural_.insert(in.name);
    if (in.result) {
        procedural_.insert(in.result->name);
        made->result = plain_declaration(*in.result);
    }
    std::vector<decl *> ports;
    for (const decl *port : in.ports) {
        ports.push_back(plain_declaration(*port));
    }
    std::vector<decl *> locals;
    for (const decl *local : in.locals) {
        procedural_.insert(local->name);
        locals.push_back(plain_declaration(*local));
    }
    made->ports = hb::common::make_array<decl *>(arena_, ports);
    made->locals = hb::common::make_array<decl *>(arena_, locals);
    made->body = statement(in.body);
    procedural_ = std::move(outer_procedural);
    return_type_ = outer_return;
    scopes_.pop_back();
    return made;
}

void desugarer::one_item(const item &it, std::vector<item> &out)
{
    item made = it;
    switch (it.kind) {
    case item_kind::DECL:
        declaration(it, out);
        return;
    case item_kind::PARAMETER:
        parameter_item(it, out);
        return;
    case item_kind::TYPEDEF:
        typedef_item(it, out);
        return;
    case item_kind::IMPORT:
        import_item(it);
        return;
    case item_kind::ASSIGN:
        made.target = target(it.target);
        made.value = value(it.value, type_of(it.target));
        break;
    case item_kind::ALWAYS: {
        std::vector<event> events(it.events.begin(), it.events.end());
        for (event &e : events) {
            e.signal = value(e.signal);
        }
        made.events = hb::common::make_array<event>(arena_, events);
        made.body = statement(it.body);
        break;
    }
    case item_kind::INITIAL:
        made.body = statement(it.body);
        break;
    case item_kind::INSTANCE: {
        auto *inst = arena_.make<instance>(*it.inst);
        for (std::span<connection> *list : {&inst->parameters, &inst->ports}) {
            std::vector<connection> copied(list->begin(), list->end());
            for (connection &c : copied) {
                c.value = c.value ? value(c.value) : nullptr;
            }
            *list = hb::common::make_array<connection>(arena_, copied);
        }
        made.inst = inst;
        break;
    }
    case item_kind::ROUTINE:
        made.sub = subroutine(*it.sub);
        break;
    case item_kind::GENVAR: {
        type_info *integer = make_type(type_info::shape::VECTOR);
        integer->is_signed = true;
        integer->is_integer = true;
        integer->width = number(32, it.loc);
        scopes_.back().names.insert_or_assign(it.name, entry{integer});
        break;
    }
    case item_kind::GENERATE_IF:
        made.value = it.value ? value(it.value) : nullptr;
        made.then_block = block(it.then_block);
        made.else_block = block(it.else_block);
        break;
    case item_kind::GENERATE_FOR: {
        auto *loop = arena_.make<stmt>(*it.loop);
        loop->start = statement(it.loop->start);
        loop->value = value(it.loop->value);
        loop->step = statement(it.loop->step);
        made.loop = loop;
        made.then_block = block(it.then_block);
        break;
    }
    case item_kind::GENERATE_BLOCK:
        made.then_block = block(it.then_block);
        break;
    }
    out.push_back(made);
}

module_decl *desugarer::run(const module_decl &m)
{
    errors_before_ = diagnostics_.error_count();
    scopes_.assign(1, {});
    imported_.clear();
    loaded_.clear();
    loading_.clear();
    procedural_.clear();
    own_names_.clear();
    whole_.clear();
    collect_names(m.items);
    find_whole_uses(m.items);
    find_drivers(m.items);
    std::vector<item> own;
    items(m.items, own);
    if (diagnostics_.error_count() != errors_before_) {
        return nullptr;
    }
    // Parameters an instance may set stay in their places; package items go ahead of them.
    std::vector<item> all = imported_;
    all.insert(all.end(), own.begin(), own.end());
    auto *made = arena_.make<module_decl>(m);
    made->items = hb::common::make_array<item>(arena_, all);
    return made;
}

std::vector<module_decl *> desugar(const std::vector<module_decl *> &modules,
                                   const std::vector<package_decl *> &packages,
                                   hb::common::arena &arena,
                                   hb::common::diagnostic_engine &diagnostics, bool flatten_ports)
{
    std::vector<module_decl *> out;
    desugarer rewriter(packages, arena, diagnostics, flatten_ports);
    for (const module_decl *m : modules) {
        if (module_decl *made = rewriter.run(*m)) {
            out.push_back(made);
        }
    }
    return out;
}

} // namespace hb::verilog
