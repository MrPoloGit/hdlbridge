library ieee;
use ieee.std_logic_1164.all;

entity bad is
  port (
    a : in  std_logic;
    y : out std_logic
  );
end entity bad;

architecture rtl of bad is
  constant unsupported_c : std_logic := '0';
begin
  y <= a;
end architecture rtl;
