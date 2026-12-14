library ieee;
use ieee.std_logic_1164.all;

entity e is
  port (d : in std_logic_vector(7 downto 0); y : out std_logic_vector(7 downto 0));
end e;

architecture rtl of e is
  constant c : std_logic_vector(7 downto 0) := x"00";
begin
  c(3 downto 0) <= d(3 downto 0);
  y <= c;
end rtl;
