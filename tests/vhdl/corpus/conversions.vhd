library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity conversions is
  port (d : in std_logic_vector(7 downto 0); n : out std_logic_vector(3 downto 0);
        msb : out std_logic; low : out std_logic_vector(6 downto 0);
        s : out signed(7 downto 0));
end conversions;

architecture rtl of conversions is
begin
  n <= std_logic_vector(to_unsigned(d'length + 1, n'length));
  msb <= std_logic(d(d'left));
  low <= d(d'left-1 downto 0);
  s <= to_signed(-2, 8);
  process (d)
  begin
    case d(0) is
      when '1' => null;
      when others => null;
    end case;
  end process;
end rtl;
