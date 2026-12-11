// options_catalog.cpp - validates and resolves --opt/--style/--style-preset.
// SPDX-License-Identifier: Apache-2.0
#include "driver/options_catalog.hpp"

#include <algorithm>
#include <charconv>
#include <format>

namespace hb::driver
{

namespace
{

// One row of docs/PLAN.md section 5's conversion-option or style-key
// table: every value the plan documents for `key`, in the plan's own
// order (`values[0]` is the plan's own "first value is the default"),
// and `accepted`, the one value this project's pipeline actually
// behaves as right now. `accepted` is usually `values[0]`; where it
// isn't, `deviation` says what this project actually does instead and
// why (docs/CHECKLIST.md's write-up for this bullet explains each one
// at more length) -- requesting any *other* listed value than
// `accepted` is always a clear "not implemented yet" error, never a
// silent no-op, even when that value is the plan's own documented
// default.
struct catalog_entry {
    std::string_view key;
    std::vector<std::string_view> values;
    std::string_view accepted;
    std::string_view why; // shown for any value other than `accepted`
};

// VHDL input and General sections of docs/PLAN.md section 5's
// conversion-option table (the "V and SV input" section is a separate,
// dedicated list below: those rows need their own, differently-worded
// "why", since no V or SV front end exists at all yet, not just an
// unimplemented value of an otherwise-real option).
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
         "flatten",
         "only '--to sv' is implemented so far (docs/CHECKLIST.md M5 is Verilog output), so this "
         "V-output-only option is never actually consulted yet"},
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
    };
    return table;
}

// 'V and SV input' rows: distinct wording, since the reason is always
// the same one thing (no Verilog/SystemVerilog front end exists at all
// yet -- docs/CHECKLIST.md M6/M7), not a per-option gap. `readmem` is
// the one exception: its own plan.md note says it "also applies to VHDL
// memory init", so it is a real, already-exercised option, not one of
// these -- see conv_catalog's sibling list below.
const std::vector<catalog_entry> &vsv_input_catalog()
{
    static const std::string_view no_front_end =
        "no Verilog/SystemVerilog front end exists yet (docs/CHECKLIST.md M6/M7)";
    static const std::vector<catalog_entry> table = {
        {"vector-type", {"infer", "slv"}, "infer", no_front_end},
        {"wildcard-case", {"matching", "if"}, "matching", no_front_end},
        {"implicit-net", {"declare", "error"}, "declare", no_front_end},
        {"hier-ref", {"error", "external"}, "error", no_front_end},
        {"initial", {"values", "drop", "error"}, "values", no_front_end},
        {"task", {"procedure", "inline", "error"}, "procedure", no_front_end},
        {"sys-task", {"drop", "report", "error"}, "drop", no_front_end},
        {"memory", {"infer", "plain", "error"}, "infer", no_front_end},
        {"unsized", {"verilog", "error"}, "verilog", no_front_end},
        {"inout", {"preserve", "split", "error"}, "preserve", no_front_end},
        {"latch", {"keep", "error"}, "keep", no_front_end},
        {"plusargs", {"error", "generic"}, "error", no_front_end},
        {"random", {"error", "uniform"}, "error", no_front_end},
    };
    return table;
}

// `readmem`'s plan.md default is "function" (wrap a memory read behind
// a function); this project's already-built memory-init lowering
// (docs/CHECKLIST.md M4) always emits the literal values directly as an
// SV unpacked-array initializer instead, which is "inline", not
// "function" -- a real, documented deviation, not a gap.
const catalog_entry &readmem_entry()
{
    static const catalog_entry entry = {
        "readmem",
        {"function", "inline", "error"},
        "inline",
        "this project's memory-init lowering always emits the literal values directly (an SV "
        "unpacked-array initializer), never wrapped behind a function",
    };
    return entry;
}

// Style keys with a small, fixed set of values (docs/PLAN.md section 5)
// that this project doesn't (yet) vary -- 'indent', 'indent-char' and
// 'line-ending' are special-cased in resolve_options instead, since
// they really do change the emitted text. Every "actual behavior"
// deviation below is a real, known gap (not a vacuous match), recorded
// here instead of silently claimed: this project rewrites output fresh
// from the IR, so it was never going to literally "keep" the source's
// own blank lines or comments, and it emits one file per entity, not
// one per source file.
const std::vector<catalog_entry> &style_catalog()
{
    static const std::vector<catalog_entry> table = {
        {"begin", {"same-line", "new-line"}, "same-line", ""},
        {"blocks", {"always", "minimal"}, "always", ""},
        {"end-labels",
         {"keep", "add", "omit"},
         "omit",
         "no trailing 'endmodule : name'-shaped label is ever emitted, since this is a freshly "
         "generated file, not a preserved/re-labeled one"},
        {"ports", {"one-per-line", "compact"}, "one-per-line", ""},
        {"align",
         {"on", "off"},
         "off",
         "no column-alignment logic exists yet: every line is emitted independently"},
        {"keyword-case",
         {"lower", "upper"},
         "lower",
         "no VHDL emitter exists yet (docs/CHECKLIST.md M6/M8), so this VHDL-output-only key is "
         "never actually consulted yet"},
        {"blank-lines",
         {"keep", "collapse"},
         "collapse",
         "every output file is synthesized fresh from the IR with the emitter's own fixed "
         "layout, not reprinted from the source, so there is no original blank-line structure "
         "to keep"},
        {"comments",
         {"keep", "strip"},
         "strip",
         "comments aren't carried from the lexer into the AST at all yet, so none can reach the "
         "output -- a real, known gap (docs/PLAN.md section 4's \"comments are kept\" promise), "
         "not a deliberate choice"},
        {"header", {"on", "off"}, "on", ""},
        {"layout",
         {"per-source", "per-unit"},
         "per-unit",
         "driver/main.cpp emits one output file per entity (per design unit), not one per input "
         "file"},
    };
    return table;
}

bool value_is_listed(const catalog_entry &entry, std::string_view value)
{
    return std::find(entry.values.begin(), entry.values.end(), value) != entry.values.end();
}

// Validates one --opt/--style key=value pair against every table it
// could belong to (conv_catalog alone also checks vsv_input_catalog and
// readmem_entry; style_catalog is on its own, since no key name is
// shared between the two sides). Appends an error and returns false if
// `key` isn't in any of them, or `value` isn't one of that key's own
// listed values; otherwise returns true with `out_accepted` set to
// whether `value` is the one this project's pipeline actually
// implements (false means "valid and documented, but not implemented
// yet" -- the caller still owes the user a clear error for that case,
// using the matched entry's own `why`).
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
        if (!validate(conv_candidates, "--opt", kv.key, kv.value, errors, &entry)) {
            continue;
        }
        if (kv.key == "multi-arch") {
            // Both 'last' (this project's existing default everywhere)
            // and 'error' are real, implemented values; 'all' isn't
            // (converting every architecture of one entity to separate
            // outputs is real work this bullet doesn't do).
            if (kv.value == "all") {
                errors.push_back(
                    "--opt multi-arch=all: not implemented yet (only 'last' and 'error' are)");
            } else if (kv.value == "error") {
                out.multi_arch_error = true;
            }
            continue;
        }
        if (kv.key == "assert") {
            if (kv.value == "drop") {
                out.drop_asserts = true;
            } else if (kv.value != "keep") {
                errors.push_back(std::format(
                    "--opt assert={}: not implemented yet (only 'keep' and 'drop' are)", kv.value));
            }
            continue;
        }
        if (kv.key == "init-value") {
            if (kv.value == "drop") {
                out.drop_init_values = true;
            } else if (kv.value != "keep") {
                errors.push_back(std::format(
                    "--opt init-value={}: not implemented yet (only 'keep' and 'drop' are)",
                    kv.value));
            }
            continue;
        }
        if (kv.value != entry->accepted) {
            errors.push_back(std::format("--opt {}={}: not implemented yet{}{}", kv.key, kv.value,
                                         entry->why.empty() ? "" : ": ", entry->why));
        }
    }

    std::vector<const catalog_entry *> style_candidates;
    for (const catalog_entry &e : style_catalog()) {
        style_candidates.push_back(&e);
    }

    // 'indent', 'indent-char' and 'line-width' have their own value
    // shapes (a number, or a number with "0 means off") rather than a
    // short fixed list, so they are resolved here directly instead of
    // through the generic catalog; 'line-ending' is a small fixed list
    // but still special-cased, since (unlike every style_catalog() row)
    // it really does change the output.
    bool compact_preset = opts.style_preset == "compact";
    if (!opts.style_preset.empty() && opts.style_preset != "default" && !compact_preset) {
        errors.push_back(
            std::format("--style-preset {}: unknown preset (expected one of: default, compact)",
                        opts.style_preset));
    }
    out.indent_width = compact_preset ? 2 : 4;

    for (const key_value &kv : opts.style_options) {
        if (kv.key == "indent") {
            int width = 0;
            auto [ptr, ec] =
                std::from_chars(kv.value.data(), kv.value.data() + kv.value.size(), width);
            if (ec != std::errc{} || ptr != kv.value.data() + kv.value.size() || width < 1 ||
                width > 8) {
                errors.push_back(
                    std::format("--style indent={}: expected a number from 1 to 8", kv.value));
                continue;
            }
            out.indent_width = width;
            continue;
        }
        if (kv.key == "indent-char") {
            if (kv.value == "space") {
                out.indent_char = ' ';
            } else if (kv.value == "tab") {
                out.indent_char = '\t';
            } else {
                errors.push_back(std::format(
                    "--style indent-char={}: unknown value (expected one of: space, tab)",
                    kv.value));
            }
            continue;
        }
        if (kv.key == "line-width") {
            int width = 0;
            auto [ptr, ec] =
                std::from_chars(kv.value.data(), kv.value.data() + kv.value.size(), width);
            if (ec != std::errc{} || ptr != kv.value.data() + kv.value.size() || width < 0) {
                errors.push_back(
                    std::format("--style line-width={}: expected a non-negative number", kv.value));
                continue;
            }
            if (width != 0) {
                errors.push_back(std::format(
                    "--style line-width={}: not implemented yet: no line-wrapping logic exists "
                    "yet (only '0', off, which is this project's actual current behavior "
                    "regardless of this key, works right now)",
                    kv.value));
            }
            continue;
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
            continue;
        }
        const catalog_entry *entry = nullptr;
        if (!validate(style_candidates, "--style", kv.key, kv.value, errors, &entry)) {
            continue;
        }
        if (kv.value != entry->accepted) {
            errors.push_back(std::format("--style {}={}: not implemented yet{}{}", kv.key, kv.value,
                                         entry->why.empty() ? "" : ": ", entry->why));
        }
    }

    return out;
}

} // namespace hb::driver
