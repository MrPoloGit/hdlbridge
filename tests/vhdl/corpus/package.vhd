package my_pkg is
  constant WIDTH : integer := 8;
  constant HALF_WIDTH : integer := WIDTH / 2;
  constant DEFERRED_ONE : integer;
end package my_pkg;

package body my_pkg is
  constant DEFERRED_ONE : integer := 1;
end package body my_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.my_pkg.all;

entity packed_signal is
  port (
    clk : in std_logic;
    x   : in std_logic_vector(WIDTH - 1 downto 0);
    y   : out std_logic_vector(WIDTH - 1 downto 0)
  );
end entity packed_signal;

architecture rtl of packed_signal is
  signal half : std_logic_vector(HALF_WIDTH - 1 downto 0);
begin
  y <= x;
end architecture rtl;
