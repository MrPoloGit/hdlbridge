library ieee;
use ieee.std_logic_1164.all;

entity e is
  generic (DEPTH : natural := 16);
  port (d : in std_logic_vector(31 downto 0); y : out std_logic_vector(31 downto 0));
end e;

architecture rtl of e is
  function clog_f(n : natural) return natural is
  begin
    for i in 0 to 31 loop
      if (2**i) >= n then
        return i;
      end if;
    end loop;
    return 32;
  end function;
  constant aw_c : natural := clog_f(DEPTH);
  constant two_c : natural := 2;
  signal idx : std_logic_vector(aw_c-1 downto 0);
  signal fix : std_logic_vector(two_c downto 0);
begin
  idx <= d(aw_c+1 downto 2);
  fix <= d(two_c downto 0);
  y <= d;
end rtl;
