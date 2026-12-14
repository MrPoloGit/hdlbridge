library ieee;
use ieee.std_logic_1164.all;

entity leaf is
  port (
    x      : in  std_logic_vector(3 downto 0);
    a      : in  std_logic := 'H';
    b      : in  std_logic_vector(3 downto 0) := (others => 'L');
    c      : in  std_logic_vector(3 downto 0) := "1010";
    y      : out std_logic_vector(3 downto 0);
    z      : out std_logic;
    unused : out std_logic
  );
end leaf;

architecture rtl of leaf is
begin
  y <= (x and c) or b;
  z <= a;
  unused <= x(0);
end rtl;

library ieee;
use ieee.std_logic_1164.all;

entity port_defaults is
  port (
    x      : in  std_logic_vector(3 downto 0);
    y0, y1 : out std_logic_vector(3 downto 0);
    z0, z1 : out std_logic
  );
end port_defaults;

architecture rtl of port_defaults is
  component leaf is
    port (
      x : in  std_logic_vector(3 downto 0);
      a : in  std_logic := '0';
      y : out std_logic_vector(3 downto 0);
      z : out std_logic
    );
  end component;
begin
  u0 : entity work.leaf port map (x => x, a => open, y => y0, z => z0);
  u1 : leaf port map (x => x, y => y1, z => z1);
end rtl;
