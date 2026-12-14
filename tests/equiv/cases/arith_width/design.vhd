library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity arith_width is
    port (
        a      : in  std_logic_vector(3 downto 0);
        b      : in  std_logic_vector(3 downto 0);
        joined : out std_logic_vector(7 downto 0);
        wraps  : out std_logic;
        carry  : out std_logic;
        square : out std_logic_vector(9 downto 0);
        picked : out std_logic
    );
end entity arith_width;

architecture rtl of arith_width is
begin
    joined <= "1010" & std_logic_vector(unsigned(a) + 1);
    wraps  <= '1' when unsigned(a) + 1 = 0 else '0';
    carry  <= '1' when unsigned(a) + unsigned(b) < unsigned(a) else '0';
    square <= "01" & std_logic_vector(unsigned(a) * unsigned(b));
    picked <= b(to_integer(unsigned(a(1 downto 0)) + 1));
end architecture rtl;
