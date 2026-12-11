library ieee;
use ieee.std_logic_1164.all;

entity good is
  port (
    a : in  std_logic;
    y : out std_logic
  );
end entity good;

architecture rtl of good is
begin
  y <= a;
end architecture rtl;
