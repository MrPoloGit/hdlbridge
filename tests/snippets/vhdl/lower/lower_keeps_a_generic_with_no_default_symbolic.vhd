library ieee;
use ieee.std_logic_1164.all;

entity e is
  generic (WIDTH : integer);
  port (d : in std_logic_vector(WIDTH-1 downto 0); y : out std_logic_vector(WIDTH-1 downto 0));
end e;

architecture rtl of e is
  constant half_c : natural := WIDTH / 2;
  signal s : std_logic_vector(half_c-1 downto 0);
begin
  s <= d(half_c-1 downto 0);
  y <= d;
end rtl;
