// test_verilog_emitter.cpp - behavior: VHDL lowered, rewritten for Verilog-2005 and rendered.
// SPDX-License-Identifier: Apache-2.0
#include <vector>

#include "common/arena.hpp"
#include "common/diagnostics.hpp"
#include "emit/sv_emitter.hpp"
#include "ir/to_verilog.hpp"
#include "testing.hpp"
#include "vhdl/lexer.hpp"
#include "vhdl/lower.hpp"
#include "vhdl/parser.hpp"

using hb::common::arena;
using hb::common::diagnostic_engine;

namespace
{

struct converted {
    std::string text;
    std::vector<std::string> problems;
    std::vector<hb::ir::lowering_warning> warnings;
};

converted compile_to_verilog(std::string_view source, arena &a, diagnostic_engine &diagnostics)
{
    hb::vhdl::lexer lex(source, "test.vhd", diagnostics);
    hb::vhdl::parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty()) {
        return {};
    }
    hb::ir::module *m =
        hb::vhdl::lower(a, diagnostics, "test.vhd", *file.entities[0], *file.architectures[0]);
    if (!m) {
        return {};
    }
    converted out;
    out.problems = hb::ir::lower_for_verilog(*m, {}, a, out.warnings);
    if (out.problems.empty()) {
        hb::emit::verilog_result result = hb::emit::emit_verilog(*m, "test.vhd");
        out.text = std::move(result.text);
        out.problems = std::move(result.errors);
    }
    return out;
}

// The same for a text that holds a package (its types are what the entity's ports use), then an
// entity and its architecture; `options` choose how ports are split.
converted compile_with_package(std::string_view source, arena &a, diagnostic_engine &diagnostics,
                               const hb::ir::verilog_options &options)
{
    hb::vhdl::lexer lex(source, "test.vhd", diagnostics);
    hb::vhdl::parser p(lex, a, diagnostics, "test.vhd");
    hb::vhdl::design_file file = p.parse_design_file();
    if (diagnostics.has_errors() || file.entities.empty() || file.architectures.empty() ||
        file.packages.empty()) {
        return {};
    }
    const hb::vhdl::package_decl &package = *file.packages[0];
    hb::vhdl::constant_table constants;
    hb::vhdl::record_constant_table record_constants;
    hb::vhdl::vector_constant_table vector_constants;
    hb::vhdl::fold_package_constants(diagnostics, "test.vhd", package, nullptr, constants,
                                     record_constants, vector_constants);
    // The last entity is the one converted; the ones before it are what it instantiates.
    hb::vhdl::entity_registry entities = hb::vhdl::build_entity_registry(
        std::vector<const hb::vhdl::entity_decl *>(file.entities.begin(), file.entities.end()),
        std::vector<const hb::vhdl::architecture_decl *>(file.architectures.begin(),
                                                         file.architectures.end()));
    hb::ir::module *m = hb::vhdl::lower(
        a, diagnostics, "test.vhd", *file.entities.back(), *file.architectures.back(), constants,
        entities, {}, package.types, {}, record_constants, package.components, vector_constants);
    hb::ir::type_package *types = hb::vhdl::lower_package_types(
        a, diagnostics, "test.vhd", package.name, package.types, constants);
    if (!m || !types) {
        return {};
    }
    std::vector<const hb::ir::type_package *> packages{types};
    converted out;
    out.problems = hb::ir::lower_for_verilog(*m, packages, a, out.warnings, options);
    if (out.problems.empty()) {
        hb::emit::verilog_result result = hb::emit::emit_verilog(*m, "test.vhd");
        out.text = std::move(result.text);
        out.problems = std::move(result.errors);
    }
    return out;
}

bool has(const std::string &text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

constexpr std::string_view counter = R"(
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;
entity counter is port (clk, rst : in std_logic; q : out unsigned(3 downto 0)); end;
architecture rtl of counter is signal c : unsigned(3 downto 0);
begin
  process (clk, rst) begin
    if rst = '1' then c <= (others => '0');
    elsif rising_edge(clk) then c <= c + 1; end if;
  end process;
  q <= c;
end;
)";

constexpr std::string_view fsm = R"(
library ieee; use ieee.std_logic_1164.all;
entity fsm is port (clk, go : in std_logic; busy : out std_logic); end;
architecture rtl of fsm is
  type state_t is (idle, run, done);
  signal state : state_t;
begin
  process (clk) begin
    if rising_edge(clk) then
      case state is
        when idle => if go = '1' then state <= run; end if;
        when run => state <= done;
        when done => state <= idle;
      end case;
    end if;
  end process;
  busy <= '1' when state = run else '0';
end;
)";

} // namespace

HB_TEST(verilog_uses_reg_wire_and_plain_always)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(counter, a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "always @(posedge clk or posedge rst) begin"));
    HB_EXPECT(has(v.text, "reg [3:0] c;"));
    HB_EXPECT(has(v.text, "output wire [3:0] q"));
    HB_EXPECT(!has(v.text, "logic"));
    HB_EXPECT(!has(v.text, "always_ff"));
}

HB_TEST(verilog_turns_enumeration_literals_into_localparams)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(fsm, a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "localparam [1:0] idle = 0;"));
    HB_EXPECT(has(v.text, "localparam [1:0] done = 2;"));
    HB_EXPECT(has(v.text, "reg [1:0] state;"));
    HB_EXPECT(!has(v.text, "typedef"));
}

HB_TEST(verilog_packs_a_record_into_a_vector)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all;
entity rec is port (d : in std_logic_vector(7 downto 0); v : in std_logic;
                    q : out std_logic_vector(7 downto 0)); end;
architecture rtl of rec is
  type pair_t is record valid : std_logic; data : std_logic_vector(7 downto 0); end record;
  signal p : pair_t;
begin
  p.valid <= v;
  p.data <= d;
  q <= p.data;
end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "wire [8:0] p;"));
    HB_EXPECT(has(v.text, "assign p[0] = v;"));
    HB_EXPECT(has(v.text, "assign p[8:1] = d;"));
    HB_EXPECT(has(v.text, "assign q = p[8:1];"));
    HB_EXPECT(!has(v.text, "struct"));
}

HB_TEST(verilog_replaces_return_and_break_with_flags)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all;
entity lead is generic (W : integer := 6);
  port (x : in std_logic_vector(W - 1 downto 0); n : out integer range 0 to 8); end;
architecture rtl of lead is
  function first_one(v : std_logic_vector) return integer is
  begin
    for i in v'range loop
      if v(i) = '1' then return i; end if;
    end loop;
    return 8;
  end function;
begin
  n <= first_one(x);
end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "hb_ret_"));
    HB_EXPECT(!has(v.text, "return "));
    HB_EXPECT(!has(v.text, "break"));
}

HB_TEST(verilog_gives_each_generic_a_typed_parameter)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all;
entity w is generic (N : integer := 4); port (d : in std_logic_vector(N - 1 downto 0);
                                              q : out std_logic_vector(N - 1 downto 0)); end;
architecture rtl of w is begin q <= d; end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "parameter integer N = 4"));
    HB_EXPECT(!has(v.text, "$error"));
}

HB_TEST(verilog_writes_a_selected_message_piece_and_leaves_out_one_built_otherwise)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all;
entity m is generic (E : boolean := false); port (d : in std_logic; q : out std_logic); end;
architecture rtl of m is
  function pick(c : boolean; t, f : string) return string is
  begin
    if c then return t; else return f; end if;
  end function;
  function made(n : integer) return string is
    variable v : string(1 to 1) := "x";
  begin
    return v;
  end function;
begin
  q <= d;
  assert d = '0' report "isa " & pick(E, "e", "i") & made(1) & " n=" & integer'image(3) severity failure;
end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(v.warnings.size() == 1);
    HB_EXPECT(has(v.text, "$display(\"Failure: isa %0s n=%0d\", (E ? \"e\" : \"i\"), 3)"));
    HB_EXPECT(!has(v.text, "pick"));
    HB_EXPECT(!has(v.text, "made"));
}

constexpr std::string_view array_port_design = R"(
library ieee; use ieee.std_logic_1164.all;
package lane_pkg is type word_array is array (0 to 3) of std_logic_vector(7 downto 0); end;
library ieee; use ieee.std_logic_1164.all; use work.lane_pkg.all;
entity lanes is port (words : in word_array; q : out std_logic_vector(7 downto 0)); end;
architecture rtl of lanes is begin q <= words(0); end;
)";

HB_TEST(verilog_array_port_is_an_error_unless_flattened_or_split)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(array_port_design, a, diagnostics, {});
    HB_EXPECT(!v.problems.empty());
    HB_EXPECT(has(v.problems[0], "array-port=flatten"));
}

HB_TEST(verilog_array_port_flatten_makes_one_vector)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(array_port_design, a, diagnostics,
                                       {hb::ir::array_ports::FLATTEN, false});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "[31:0] words"));
    HB_EXPECT(has(v.text, "words[31:24]"));
}

HB_TEST(verilog_array_port_split_makes_a_port_per_element)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(array_port_design, a, diagnostics,
                                       {hb::ir::array_ports::SPLIT, false});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "words_0"));
    HB_EXPECT(has(v.text, "words_3"));
    HB_EXPECT(has(v.text, "assign words = {words_0"));
}

constexpr std::string_view record_port_design = R"(
library ieee; use ieee.std_logic_1164.all;
package link_pkg is
  type req_t is record addr : std_logic_vector(3 downto 0); valid : std_logic; end record;
end;
library ieee; use ieee.std_logic_1164.all; use work.link_pkg.all;
entity link is port (req : in req_t; q : out std_logic); end;
architecture rtl of link is begin q <= req.valid and req.addr(0); end;
)";

HB_TEST(verilog_record_flatten_gives_each_field_a_port)
{
    arena a;
    diagnostic_engine diagnostics;
    converted packed = compile_with_package(record_port_design, a, diagnostics, {});
    HB_EXPECT(packed.problems.empty());
    HB_EXPECT(has(packed.text, "[4:0] req"));
    arena b;
    diagnostic_engine more;
    converted v =
        compile_with_package(record_port_design, b, more, {hb::ir::array_ports::ERROR, true});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "[3:0] req_addr"));
    HB_EXPECT(has(v.text, "req_valid"));
    HB_EXPECT(has(v.text, "assign req = {req_valid"));
}

constexpr std::string_view inout_record_design = R"(
library ieee; use ieee.std_logic_1164.all;
package bus_pkg is
  type bus_t is record data : std_logic_vector(7 downto 0); oe : std_logic; end record;
end;
library ieee; use ieee.std_logic_1164.all; use work.bus_pkg.all;
entity tri is port (en : in std_logic; d : in std_logic_vector(7 downto 0); b : inout bus_t); end;
architecture rtl of tri is begin
  b.data <= d when en = '1' else (others => 'Z');
  b.oe <= en;
end;
)";

HB_TEST(verilog_inout_record_is_split_with_no_alias)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(inout_record_design, a, diagnostics,
                                       {hb::ir::array_ports::ERROR, true});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "inout  wire [7:0] b_data"));
    HB_EXPECT(has(v.text, "assign b_data = "));
    HB_EXPECT(!has(v.text, "wire [8:0] b;"));
}

HB_TEST(verilog_split_inout_port_cannot_be_used_whole)
{
    arena a;
    diagnostic_engine diagnostics;
    std::string whole(inout_record_design);
    whole.replace(whole.find("  b.data <="), whole.size() - whole.find("  b.data <="),
                  "  b <= b;\nend;\n");
    converted v = compile_with_package(whole, a, diagnostics, {hb::ir::array_ports::ERROR, true});
    HB_EXPECT(!v.problems.empty());
    HB_EXPECT(has(v.problems[0], "used whole"));
}

constexpr std::string_view array_signal_design = R"(
library ieee; use ieee.std_logic_1164.all;
package sig_pkg is type word_array is array (0 to 3) of std_logic_vector(7 downto 0); end;
library ieee; use ieee.std_logic_1164.all; use work.sig_pkg.all;
entity rotate is port (a : in word_array; b : out word_array); end;
architecture rtl of rotate is begin
  b(0) <= a(1); b(1) <= a(2); b(2) <= a(3); b(3) <= a(0);
end;
library ieee; use ieee.std_logic_1164.all; use work.sig_pkg.all;
entity top is port (x : in std_logic_vector(7 downto 0); q : out std_logic_vector(7 downto 0)); end;
architecture rtl of top is
  signal mid, back : word_array;
begin
  mid(0) <= x; mid(1) <= x; mid(2) <= x; mid(3) <= x;
  lanes : entity work.rotate port map (a => mid, b => back);
  q <= back(0);
end;
)";

HB_TEST(verilog_array_signal_flatten_joins_words_into_the_port)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(array_signal_design, a, diagnostics,
                                       {hb::ir::array_ports::FLATTEN, false});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, ".a({mid[0], mid[1], mid[2], mid[3]})"));
    // The output goes through a wire that the words copy.
    HB_EXPECT(has(v.text, ".b(hb_pin_0)"));
    HB_EXPECT(has(v.text, "assign back[0] = hb_pin_0[31:24];"));
}

HB_TEST(verilog_array_signal_split_connects_word_by_word)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_with_package(array_signal_design, a, diagnostics,
                                       {hb::ir::array_ports::SPLIT, false});
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, ".a_0(mid[0])"));
    HB_EXPECT(has(v.text, ".b_3(back[3])"));
}

HB_TEST(verilog_process_reading_only_a_target_index_needs_no_initial_copy)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;
entity onehot is port (s : in std_logic_vector(2 downto 0); q : out std_logic_vector(7 downto 0)); end;
architecture rtl of onehot is begin
  process (s) begin
    q <= (others => '0');
    q(to_integer(unsigned(s))) <= '1';
  end process;
end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    HB_EXPECT(has(v.text, "always @*"));
    // 's' is read, so '@*' runs; a second copy in 'initial' would be one Yosys cannot read.
    HB_EXPECT(!has(v.text, "initial begin"));
}

HB_TEST(verilog_process_reading_nothing_still_gets_an_initial_copy)
{
    arena a;
    diagnostic_engine diagnostics;
    converted v = compile_to_verilog(R"(
library ieee; use ieee.std_logic_1164.all;
entity konst is port (s : in std_logic; q : out std_logic_vector(3 downto 0)); end;
architecture rtl of konst is begin
  process (s) begin
    q <= "0101";
  end process;
end;
)",
                                     a, diagnostics);
    HB_EXPECT(v.problems.empty());
    // Nothing is read, so '@*' never runs: the copy in 'initial' is what sets the value.
    HB_EXPECT(has(v.text, "initial begin"));
}
