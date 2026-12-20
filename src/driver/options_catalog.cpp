// options_catalog.cpp - validates and resolves --opt/--style/--style-preset.
// SPDX-License-Identifier: Apache-2.0
#include "driver/options_catalog.hpp"

#include <memory>
#include <algorithm>
#include <charconv>
#include <format>

namespace hb::driver
{

namespace
{

// One row of docs/PLAN.md section 5's option table: all documented values for `key`
// (values[0] is the plan's default) and `accepted`, the one value implemented here.
// `deviation` explains a mismatch. Other listed values error as "not implemented yet".
struct catalog_entry {
    std::string_view key;
    std::vector<std::string_view> values;
    std::string_view accepted;
    std::string_view why; // shown for any value other than `accepted`
};

// VHDL input and General sections of docs/PLAN.md section 5's option table. The "V and SV input"
// section is a separate list below.
const std::vector<catalog_entry> &conv_catalog()
{
    static const std::vector<catalog_entry> table = {
        {"multi-arch", {"last", "all", "error"}, "last", ""}, // special-cased, see resolve_options
        {"configuration",
         {"error", "blackbox"},
         "error",
         "VHDL 'configuration' declarations aren't parsed yet (docs/CHECKLIST.md M4), so there "
         "is nothing to blackbox"},
        {"lib-collision",
         {"prefix", "error"},
         "error",
         "this project doesn't model separate VHDL libraries yet: any name declared twice, "
         "anywhere, is already a hard 'declared more than once' error, which is this value, "
         "not the plan's own documented default"},
        {"enum-clash",
         {"prefix", "error"},
         "error",
         "an enumeration literal declared twice, in one or two types, is already a hard "
         "'declared more than once' error (the same name-uniqueness check every declaration "
         "gets); prefixing one of them to disambiguate instead isn't built"},
        {"overload",
         {"mangle", "error"},
         "error",
         "this project has no overload resolution: a second function declared with the same "
         "name, any parameter types, is already a hard 'declared more than once' error"},
        {"generic-width",
         {"keep", "specialize", "error"},
         "keep",
         "a generic is always emitted as a real SV 'parameter', never specialized away into a "
         "literal per instantiation"},
        {"unconstrained-port", {"parameter", "specialize"}, "parameter", ""},
        {"unconstrained-type",
         {"specialize", "error"},
         "error",
         "a type with no determinable constraint already fails to lower elsewhere, before this "
         "option would ever matter"},
        {"generic-package",
         {"specialize", "error"},
         "error",
         "VHDL generic packages aren't parsed at all yet"},
        {"proc-signal",
         {"inline", "error"},
         "error",
         "a process's declarative part only accepts 'variable' so far; a 'signal' there is "
         "already an unsupported-declaration parse error"},
        {"pkg-signal", {"error", "keep"}, "error", ""},
        {"user-attr",
         {"map", "keep", "drop"},
         "map",
         "a VHDL 'attribute' declaration isn't parsed at all yet (an unsupported-declaration "
         "error, independent of this option's value -- none of map/keep/drop can be exercised "
         "until that parses)"},
        {"record", {"packed", "flatten", "error"}, "packed", ""},
        {"integer", {"sized", "int"}, "sized", ""},
        {"range-check",
         {"drop", "assert"},
         "drop",
         "no range-check assertions are synthesized at all yet"},
        {"nine-value", {"map", "error"}, "map", ""},
        {"read-after-write", {"temp", "error"}, "temp", ""},
        {"state-variable", {"hoist", "error"}, "hoist", ""},
        {"width", {"explicit", "minimal"}, "explicit", ""},
        {"init-value", {"keep", "drop", "error"}, "keep", ""}, // special-cased, see resolve_options
        {"wait-process", {"ff", "error"}, "ff", ""},
        {"shared-var", {"ram", "keep", "error"}, "ram", ""},
        {"aggregate-target",
         {"concat", "split"},
         "concat",
         "an aggregate assignment target ('(a, b) <= ...') isn't parsed at all yet"},
        {"fixed-point", {"error", "blackbox"}, "error", "fixed-point lowering is later (plan.md)"},
        {"float", {"error", "blackbox"}, "error", "fixed-point/float lowering is later (plan.md)"},
        {"external-name",
         {"error", "hier"},
         "error",
         "VHDL external names ('<< ... >>') aren't parsed at all yet; any attempt already hits "
         "an unrelated parse error"},
        {"array-port",
         {"flatten", "split", "error"},
         "error",
         "Verilog output has no array ports; 'flatten' makes one a single vector and 'split' one "
         "port per element. SystemVerilog to VHDL takes 'flatten' too"},
        // General
        {"keyword-name", {"escape", "suffix"}, "escape", ""},
        {"helpers",
         {"local", "package"},
         "local",
         "no helper function or task is ever synthesized separately from the design's own "
         "subprograms, so there is nothing to place in a package yet"},
        {"assert", {"keep", "drop", "translate", "error"}, "keep", ""}, // special-cased
        {"verif",
         {"error", "skip", "keep"},
         "error",
         "no construct is classified as verification-only (vs. synthesizable) yet, beyond what "
         "the 'assert' option already covers on its own"},
        {"boundary",
         {"warn", "wrapper", "error"},
         "warn",
         "no clock-domain or similar boundary-crossing detection exists yet to warn about"},
        {"vendor-prim",
         {"by target", "blackbox", "error"},
         "by target",
         "no vendor primitive is recognized at all yet, so none is ever blackboxed or rejected"},
        {"unsupported", {"error", "blackbox"}, "error", ""},
        {"clocked-process", {"keep", "split"}, "keep", ""}, // special-cased
    };
    return table;
}

// 'V and SV input' rows. Values other than the first are only acted on for Verilog input; a
// row's `why` says what is missing for the values resolve_verilog() doesn't know.
const std::vector<catalog_entry> &vsv_input_catalog()
{
    static const std::vector<catalog_entry> table = {
        {"vector-type", {"infer", "slv"}, "infer", "internal signals are always inferred"},
        {"wildcard-case", {"matching", "if"}, "matching", ""},
        {"implicit-net", {"declare", "error"}, "declare", ""},
        {"hier-ref", {"error", "external"}, "error", "hierarchical names aren't parsed yet"},
        {"initial", {"values", "drop", "error"}, "values", ""},
        {"task", {"procedure", "inline", "error"}, "procedure", ""},
        {"sys-task", {"drop", "report", "error"}, "drop", "no 'report' is made from a task yet"},
        {"memory", {"infer", "plain", "error"}, "infer", "only for Verilog and SV input"},
        {"unsized", {"verilog", "error"}, "verilog", "only for Verilog and SV input"},
        {"inout", {"preserve", "split", "error"}, "preserve", "ports aren't split yet"},
        {"latch", {"keep", "error"}, "keep", ""},
        {"plusargs", {"error", "generic"}, "error", "plusargs aren't turned into generics yet"},
        {"random", {"error", "uniform"}, "error", "'$random' isn't converted yet"},
    };
    return table;
}

// The 'V and SV input' values the Verilog front end can act on; false for any other.
// Whether the run reads Verilog: its extensions say so, or the target can't be anything else.
bool reads_verilog(const options &opts)
{
    return opts.to == target_language::VHDL ||
           std::ranges::all_of(opts.inputs, [](const std::string &input) {
               return input.ends_with(".v") || input.ends_with(".sv");
           });
}

bool resolve_verilog(std::string_view key, std::string_view value, hb::verilog::lower_options &out)
{
    using hb::verilog::initial_style;
    using hb::verilog::task_style;
    if (key == "task") {
        out.tasks = task_style::PROCEDURE;
        if (value == "inline") {
            out.tasks = task_style::INLINE;
        } else if (value == "error") {
            out.tasks = task_style::ERROR;
        }
    } else if (key == "initial") {
        out.initial = initial_style::VALUES;
        if (value == "drop") {
            out.initial = initial_style::DROP;
        } else if (value == "error") {
            out.initial = initial_style::ERROR;
        }
    } else if (key == "wildcard-case") {
        out.matching_case = value == "matching";
    } else if (key == "implicit-net") {
        out.declare_implicit = value == "declare";
    } else if (key == "latch") {
        out.error_on_latch = value == "error";
    } else if (key == "memory") { // 'plain' and 'infer' are both a plain array
        out.error_on_memory = value == "error";
    } else if (key == "unsized") {
        out.error_on_unsized = value == "error";
    } else if (key == "sys-task" && value != "report") {
        out.error_on_system_task = value == "error";
    } else if (key == "inout" && value != "split") {
        out.error_on_inout = value == "error";
    } else {
        return false;
    }
    return true;
}

// True if `key` is a VHDL-input option that is now fully handled: its default, or 'error'.
bool resolve_refusal(std::string_view key, std::string_view value, hb::vhdl::refusals &out)
{
    bool is_error = value == "error";
    if (key == "nine-value") {
        out.nine_value = is_error;
    } else if (key == "read-after-write") {
        out.read_after_write = is_error;
    } else if (key == "state-variable") {
        out.state_variables = is_error;
    } else if (key == "wait-process") {
        out.wait_process = is_error;
    } else if (key == "shared-var" && value != "keep") {
        out.shared_variables = is_error;
    } else {
        return false;
    }
    return true;
}

// `readmem`'s plan.md default is "function"; memory initialization is always written out as
// literal values instead. A real, documented deviation, not a gap.
const catalog_entry &readmem_entry()
{
    static const catalog_entry entry = {
        "readmem",
        {"function", "inline", "error"},
        "inline",
        "memory contents are written into the output as literal initial values, never loaded by "
        "a function when the output is simulated or synthesized",
    };
    return entry;
}

// Style keys with a small fixed value set (docs/PLAN.md section 5) this project doesn't vary.
// 'indent', 'indent-char', 'line-ending' are resolved in resolve_options (they change output).
// Known gaps: rebuilt from the IR (no source blank lines or comments); one file per entity.
const std::vector<catalog_entry> &style_catalog()
{
    static const std::vector<catalog_entry> table = {
        {"begin", {"same-line", "new-line"}, "same-line", ""},
        {"blocks", {"always", "minimal"}, "always", ""},
        {"end-labels",
         {"keep", "add", "omit"},
         "omit",
         "only VHDL output adds end labels, and the source's own aren't recorded to keep"},
        {"ports", {"one-per-line", "compact"}, "one-per-line", "only VHDL output has it"},
        {"align", {"on", "off"}, "off", "only VHDL output has it"},
        {"keyword-case", {"lower", "upper"}, "lower", ""}, // special-cased
        {"blank-lines", {"keep", "collapse"}, "collapse", "only VHDL output has 'keep'"},
        {"comments", {"keep", "strip"}, "keep", ""}, // special-cased
        {"header", {"on", "off"}, "on", "only VHDL output can leave it out"},
        {"layout", {"per-source", "per-unit"}, "per-unit", "only VHDL output has 'per-source'"},
    };
    return table;
}

// The style keys only VHDL output acts on. True if `kv` was one of them.
bool resolve_vhdl_style(const key_value &kv, resolved_settings &out)
{
    if (kv.key == "keyword-case") {
        out.upper_keywords = kv.value == "upper";
    } else if (kv.key == "header") {
        out.header = kv.value == "on";
    } else if (kv.key == "end-labels" && kv.value != "keep") {
        out.end_labels = kv.value == "add";
    } else if (kv.key == "ports") {
        out.compact_ports = kv.value == "compact";
    } else if (kv.key == "align") {
        out.align = kv.value == "on";
    } else if (kv.key == "blank-lines") {
        out.keep_blank_lines = kv.value == "keep";
    } else if (kv.key == "layout") {
        out.per_source = kv.value == "per-source";
    } else {
        return false;
    }
    return true;
}

// 'line-width=N': 0 is off. VHDL output wraps at 40 columns or more.
void resolve_line_width(std::string_view value, bool is_vhdl, resolved_settings &out,
                        std::vector<std::string> &errors)
{
    int width = 0;
    auto [ptr, ec] = std::from_chars(value.data(), std::to_address(value.end()), width);
    if (ec != std::errc{} || ptr != std::to_address(value.end()) || width < 0) {
        errors.push_back(
            std::format("--style line-width={}: expected a non-negative number", value));
    } else if (width != 0 && !is_vhdl) {
        errors.push_back(std::format(
            "--style line-width={}: not implemented yet: only VHDL output is wrapped", value));
    } else if (width != 0 && width < 40) {
        errors.push_back(
            std::format("--style line-width={}: expected 0 (off) or 40 or more", value));
    } else {
        out.line_width = width;
    }
}

bool value_is_listed(const catalog_entry &entry, std::string_view value)
{
    return std::find(entry.values.begin(), entry.values.end(), value) != entry.values.end();
}

// Validates one --opt/--style key=value pair against every table it could belong to.
// Returns false, with an error, if the key or value is unknown. Otherwise sets `out_accepted`
// to whether the pipeline implements the value (false: valid, not implemented yet).
bool validate(const std::vector<const catalog_entry *> &candidates, std::string_view flag,
              std::string_view key, std::string_view value, std::vector<std::string> &errors,
              const catalog_entry **out_entry)
{
    for (const catalog_entry *entry : candidates) {
        if (entry->key != key) {
            continue;
        }
        if (!value_is_listed(*entry, value)) {
            std::string listed;
            for (std::size_t i = 0; i < entry->values.size(); ++i) {
                listed += entry->values[i];
                if (i + 1 < entry->values.size()) {
                    listed += ", ";
                }
            }
            errors.push_back(std::format("{} {}={}: unknown value (expected one of: {})", flag, key,
                                         value, listed));
            return false;
        }
        *out_entry = entry;
        return true;
    }
    errors.push_back(std::format("{} {}=...: unknown key '{}'", flag, key, key));
    return false;
}

void not_implemented(std::string_view flag, const key_value &kv, const catalog_entry &entry,
                     std::vector<std::string> &errors)
{
    errors.push_back(std::format("{} {}={}: not implemented yet{}{}", flag, kv.key, kv.value,
                                 entry.why.empty() ? "" : ": ", entry.why));
}

// 'array-port' and 'record', which say what shape ports take. False for any other key or value.
bool resolve_port_shape(const key_value &kv, const options &opts, resolved_settings &out,
                        std::vector<std::string> &errors)
{
    // A later value replaces an earlier one, so each starts from the default.
    if (kv.key == "array-port") {
        out.flatten_array_ports = false;
        out.split_array_ports = false;
    }
    if (kv.key == "record") {
        out.flatten_records = false;
        out.refuse.records = kv.value == "error";
        if (out.refuse.records) {
            return true;
        }
    }
    if (kv.key == "array-port" && (kv.value == "flatten" || kv.value == "split")) {
        // VHDL output takes 'flatten' for SystemVerilog's array ports.
        bool is_vhdl_flatten = opts.to == target_language::VHDL && kv.value == "flatten";
        if (opts.to != target_language::VERILOG && !is_vhdl_flatten) {
            errors.push_back(
                std::format("--opt array-port={}: not available for this output", kv.value));
        }
        out.flatten_array_ports = kv.value == "flatten";
        out.split_array_ports = kv.value == "split";
        return true;
    }
    if (kv.key == "record" && kv.value == "flatten") {
        if (opts.to != target_language::VERILOG) {
            errors.emplace_back("--opt record=flatten: only Verilog output has records to "
                                "flatten; SystemVerilog keeps them as packed structs");
        }
        out.flatten_records = true;
        return true;
    }
    return false;
}

// One '--opt' whose key and value the catalog knows.
void resolve_conv_option(const key_value &kv, const catalog_entry &entry, const options &opts,
                         resolved_settings &out, std::vector<std::string> &errors)
{
    if (kv.key == "multi-arch") {
        // 'last' (this project's default) and 'error' are implemented; 'all' is not (it needs
        // separate outputs per architecture).
        if (kv.value == "all") {
            errors.emplace_back(
                "--opt multi-arch=all: not implemented yet (only 'last' and 'error' are)");
        }
        out.multi_arch_error = kv.value == "error";
        return;
    }
    if (resolve_port_shape(kv, opts, out, errors)) {
        return;
    }
    if (kv.key == "assert") {
        out.drop_asserts = kv.value == "drop";
        if (kv.value != "drop" && kv.value != "keep") {
            errors.push_back(std::format(
                "--opt assert={}: not implemented yet (only 'keep' and 'drop' are)", kv.value));
        }
        return;
    }
    if (kv.key == "init-value") {
        out.drop_init_values = kv.value == "drop";
        out.refuse.initial_values = kv.value == "error";
        return;
    }
    if (resolve_refusal(kv.key, kv.value, out.refuse)) {
        return;
    }
    if (kv.key == "clocked-process") {
        out.split_clocked = kv.value == "split";
        return;
    }
    bool is_verilog_row = std::any_of(vsv_input_catalog().begin(), vsv_input_catalog().end(),
                                      [&](const catalog_entry &row) { return row.key == kv.key; });
    if (is_verilog_row && reads_verilog(opts) && resolve_verilog(kv.key, kv.value, out.verilog)) {
        return;
    }
    if (kv.value != entry.accepted) {
        not_implemented("--opt", kv, entry, errors);
    }
}

// The '--style' keys that the catalog doesn't check. False for any other key.
bool resolve_text_layout(const key_value &kv, const options &opts, resolved_settings &out,
                         std::vector<std::string> &errors)
{
    if (kv.key == "indent") {
        int width = 0;
        auto [ptr, ec] = std::from_chars(kv.value.data(), std::to_address(kv.value.end()), width);
        if (ec != std::errc{} || ptr != std::to_address(kv.value.end()) || width < 1 || width > 8) {
            errors.push_back(
                std::format("--style indent={}: expected a number from 1 to 8", kv.value));
            return true;
        }
        out.indent_width = width;
        return true;
    }
    if (kv.key == "indent-char") {
        if (kv.value == "space") {
            out.indent_char = ' ';
        } else if (kv.value == "tab") {
            out.indent_char = '\t';
        } else {
            errors.push_back(std::format(
                "--style indent-char={}: unknown value (expected one of: space, tab)", kv.value));
        }
        return true;
    }
    if (kv.key == "line-width") {
        resolve_line_width(kv.value, opts.to == target_language::VHDL, out, errors);
        return true;
    }
    if (kv.key == "line-ending") {
        if (kv.value == "lf") {
            out.crlf = false;
        } else if (kv.value == "crlf") {
            out.crlf = true;
        } else {
            errors.push_back(std::format(
                "--style line-ending={}: unknown value (expected one of: lf, crlf)", kv.value));
        }
        return true;
    }
    return false;
}

void resolve_style_option(const key_value &kv, const catalog_entry &entry, const options &opts,
                          resolved_settings &out, std::vector<std::string> &errors)
{
    if (opts.to == target_language::VHDL && resolve_vhdl_style(kv, out)) {
        return;
    }
    if (kv.key == "comments") {
        out.strip_comments = kv.value == "strip";
        return;
    }
    if (kv.value != entry.accepted) {
        not_implemented("--style", kv, entry, errors);
    }
}

} // namespace

resolved_settings resolve_options(const options &opts, std::vector<std::string> &errors)
{
    resolved_settings out;

    std::vector<const catalog_entry *> conv_candidates;
    for (const catalog_entry &e : conv_catalog()) {
        conv_candidates.push_back(&e);
    }
    for (const catalog_entry &e : vsv_input_catalog()) {
        conv_candidates.push_back(&e);
    }
    conv_candidates.push_back(&readmem_entry());

    for (const key_value &kv : opts.conv_options) {
        const catalog_entry *entry = nullptr;
        if (validate(conv_candidates, "--opt", kv.key, kv.value, errors, &entry)) {
            resolve_conv_option(kv, *entry, opts, out, errors);
        }
    }

    std::vector<const catalog_entry *> style_candidates;
    for (const catalog_entry &e : style_catalog()) {
        style_candidates.push_back(&e);
    }

    // 'indent', 'indent-char' and 'line-width' have number-shaped values, so they are resolved here
    // rather than through the generic catalog. 'line-ending' is a fixed list but still
    // special-cased, since it really changes the output.
    bool compact_preset = opts.style_preset == "compact";
    if (!opts.style_preset.empty() && opts.style_preset != "default" && !compact_preset) {
        errors.push_back(
            std::format("--style-preset {}: unknown preset (expected one of: default, compact)",
                        opts.style_preset));
    }
    out.indent_width = compact_preset ? 2 : 4;

    for (const key_value &kv : opts.style_options) {
        if (resolve_text_layout(kv, opts, out, errors)) {
            continue;
        }
        const catalog_entry *entry = nullptr;
        if (validate(style_candidates, "--style", kv.key, kv.value, errors, &entry)) {
            resolve_style_option(kv, *entry, opts, out, errors);
        }
    }

    return out;
}
} // namespace hb::driver
