library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity t is
  port (a : in std_ulogic_vector(5 downto 0); q : out std_ulogic_vector(7 downto 0));
end entity;

architecture rtl of t is
  type rom_t is array (0 to 63) of std_ulogic_vector(7 downto 0);
  constant rom : rom_t := (
    x"00", x"01", x"02", x"03", x"04", x"05", x"06", x"07",
    x"08", x"09", x"0A", x"0B", x"0C", x"0D", x"0E", x"0F",
    x"10", x"11", x"12", x"13", x"14", x"15", x"16", x"17",
    x"18", x"19", x"1A", x"1B", x"1C", x"1D", x"1E", x"1F",
    x"20", x"21", x"22", x"23", x"24", x"25", x"26", x"27",
    x"28", x"29", x"2A", x"2B", x"2C", x"2D", x"2E", x"2F",
    x"30", x"31", x"32", x"33", x"34", x"35", x"36", x"37",
    x"38", x"39", x"3A", x"3B", x"3C", x"3D", x"3E", x"3F");
begin
  q <= rom(to_integer(unsigned(a)));
end architecture;
