library ieee;
use ieee.std_logic_1164.all;

entity e is
  port (a : in std_logic; y : out std_logic);
end e;

architecture rtl of e is
begin
  process(a)
    variable v : std_logic := '0';
  begin
    v := v xor a;
    y <= v;
  end process;
end rtl;
