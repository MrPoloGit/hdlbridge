library ieee;
use ieee.std_logic_1164.all;

entity logic_gate is
  port (a : in std_logic; y, z : out std_logic);
end entity;

entity other is
  port (a : in std_logic; bit : out std_logic);
end entity;

architecture rtl of other is
begin
  bit <= a;
end architecture;

architecture rtl of logic_gate is
  signal Wire : std_logic;
  signal reg : std_logic;
begin
  wire <= a;
  REG <= wire;
  y <= reg;
  z <= wire;
end architecture;
