library ieee;
use ieee.std_logic_1164.all;
use work.types.all;

entity user is
  port (a : in std_logic; y : out std_logic);
end entity;

architecture rtl of user is
  signal p : pair;
begin
  p.other <= a;
  p.logic <= a;
  y <= p.other;
end architecture;
