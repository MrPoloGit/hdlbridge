library ieee;
use ieee.std_logic_1164.all;

entity bad is
  port (
    a : in  std_logic;
    y : out std_logic
  );
end entity bad;

architecture rtl of bad is
  alias unsupported_a : std_logic is a;
begin
  y <= a;
end architecture rtl;
