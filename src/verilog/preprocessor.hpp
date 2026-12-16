// preprocessor.hpp - `define, `ifdef and `include, applied to tokens.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "common/arena.hpp"
#include "common/source_manager.hpp"
#include "verilog/lexer.hpp"

namespace hb::verilog
{

// Macros stay defined from one file to the next, as in one compilation unit. Token text lives in
// `arena`, so the tokens outlive this object.
class preprocessor
{
  public:
    preprocessor(hb::common::arena &arena, hb::common::diagnostic_engine &diagnostics,
                 std::vector<std::string> include_dirs);

    void define(std::string_view name, std::string_view body);

    // Appends the file's tokens to `out`, without the END token. `default_nettype shows up as a
    // DIRECTIVE token "nettype_none" or "nettype_wire". False if the file can't be read.
    bool add_file(const std::string &path, hb::common::comment_table *comments,
                  std::vector<token> &out);
    // The same for text already in memory; `path` names it in diagnostics and for `include.
    void add_text(const std::string &path, std::string_view source,
                  hb::common::comment_table *comments, std::vector<token> &out);

  private:
    struct macro {
        std::vector<std::string_view> parameters;
        std::vector<std::vector<token>> defaults; // SV: by parameter; empty where there is none
        std::vector<bool> has_default;
        std::vector<token> body;
        bool has_parameters = false;
    };
    struct condition {
        bool is_active = false;
        bool was_taken = false;
        bool is_parent_active = false;
    };

    std::string_view keep(std::string_view text);
    void error(const token &at, std::string message);
    bool is_active() const { return conditions_.empty() || conditions_.back().is_active; }
    void process(const std::vector<token> &in, std::vector<token> &out);
    void directive(const std::vector<token> &in, std::size_t &i, std::vector<token> &out);
    bool conditional(const std::vector<token> &in, std::size_t &i);
    void define_macro(const std::vector<token> &in, std::size_t &i);
    static void define_parameters(const std::vector<token> &in, std::size_t &i, macro &m);
    static bool bind_arguments(const macro &m, std::vector<std::vector<token>> &arguments);
    void include(const std::vector<token> &in, std::size_t &i, std::vector<token> &out);
    void expand(const std::vector<token> &in, std::size_t &i, std::vector<token> &out);
    void join(std::vector<token> &body);
    static bool read_arguments(const std::vector<token> &in, std::size_t &i,
                               std::vector<std::vector<token>> &arguments);

    hb::common::arena &arena_;
    hb::common::diagnostic_engine &diagnostics_;
    std::vector<std::string> include_dirs_;
    std::map<std::string, macro, std::less<>> macros_;
    std::vector<condition> conditions_;
    int depth_ = 0;
    std::size_t expanded_ = 0; // tokens made by macros so far
};

} // namespace hb::verilog
