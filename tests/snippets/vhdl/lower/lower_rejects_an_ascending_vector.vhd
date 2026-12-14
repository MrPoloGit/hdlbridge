library ieee;
use ieee.std_logic_1164.all;

entity e is
  port (y : out std_logic);
end e;

architecture rtl of e is
  signal v : std_logic_vector(0 to 3);
begin
  v <= "1000";
  y <= v(0);
end rtl;
