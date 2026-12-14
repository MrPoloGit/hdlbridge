library ieee;
use ieee.std_logic_1164.all;

entity gate_leaf is
  generic (EN : boolean := false);
  port (d : in std_logic; q : out std_logic);
end gate_leaf;

architecture rtl of gate_leaf is
begin
  q <= d when EN else '0';
end rtl;

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity record_arrays is
  port (
    d          : in  std_logic;
    f0, f2, g  : out std_logic;
    n0, n2     : out std_logic_vector(3 downto 0)
  );
end record_arrays;

architecture rtl of record_arrays is
  type bool_t is array (2 downto 0) of boolean;
  type nat_t is array (0 to 2) of natural;
  type cfg_t is record
    flag : bool_t;
    num  : nat_t;
  end record;
  constant cfg_c : cfg_t := (
    flag => (true, false, false),
    num  => (1, 5, 9)
  );
begin
  f0 <= d when cfg_c.flag(0) else '0';
  f2 <= d when cfg_c.flag(2) else '0';
  n0 <= std_logic_vector(to_unsigned(cfg_c.num(0), 4));
  n2 <= std_logic_vector(to_unsigned(cfg_c.num(2), 4));

  u0 : entity work.gate_leaf generic map (EN => cfg_c.flag(2)) port map (d => d, q => g);
end rtl;
