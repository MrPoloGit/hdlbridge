library ieee;
use ieee.std_logic_1164.all;
package codes is
  constant low_c  : std_ulogic_vector(1 downto 0) := "01";
  constant pair_c : std_ulogic_vector(3 downto 0) := low_c & low_c;
  constant mask_c : std_ulogic_vector(3 downto 0);
  constant idle_c : std_ulogic_vector(3 downto 0) := x"0";
end package;
package body codes is
  constant mask_c : std_ulogic_vector(3 downto 0) := x"F";
end package body;
library ieee;
use ieee.std_logic_1164.all;
use work.codes.all;
entity e is
  port (a : in std_ulogic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  idle_c <= a;
end rtl;
