library ieee;
use ieee.std_logic_1164.all;

entity e is
  generic (DEPTH : natural := 16);
  port (d : in std_logic_vector(31 downto 0); y : out std_logic_vector(31 downto 0));
end e;

architecture rtl of e is
  type rom_t is array (0 to 1) of std_logic;
  constant c : rom_t := (others => d(0));
begin
  y <= d;
end rtl;
