library ieee;
use ieee.std_logic_1164.all;

entity e is
  port (clk, rst, en, d : in std_logic; q : out std_logic);
end e;

architecture rtl of e is
begin
  process (rst, clk)
  begin
    if rst = '0' and en = '1' then
      q <= '0';
    elsif rising_edge(clk) then
      q <= d;
    end if;
  end process;
end rtl;
