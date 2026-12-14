library ieee;
use ieee.std_logic_1164.all;

entity e is
  generic (W : natural := 8);
  port (d : in std_logic; y : out std_logic_vector(W-1 downto 0));
end e;

architecture rtl of e is
begin
  y <= (others => d);
end rtl;
