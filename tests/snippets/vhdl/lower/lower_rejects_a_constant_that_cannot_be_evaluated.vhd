library ieee;
use ieee.std_logic_1164.all;

entity e is
  generic (DEPTH : natural := 16);
  port (d : in std_logic_vector(31 downto 0); y : out std_logic_vector(31 downto 0));
end e;

architecture rtl of e is
  function f(n : natural) return natural is
  begin
    return f(n);
  end function;
  constant c : natural := f(1);
begin
  y <= d;
end rtl;
