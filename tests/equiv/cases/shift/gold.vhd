-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity shift is
    port (
        a     : in  std_logic_vector(7 downto 0);
        shl_r : out std_logic_vector(7 downto 0);
        shr_u : out std_logic_vector(7 downto 0);
        shr_s : out std_logic_vector(7 downto 0);
        absv  : out std_logic_vector(7 downto 0)
    );
end shift;

architecture rtl of shift is
begin
    shl_r <= std_logic_vector(shift_left(unsigned(a), 3));
    shr_u <= std_logic_vector(shift_right(unsigned(a), 3));
    shr_s <= std_logic_vector(shift_right(signed(a), 3));
    absv <= std_logic_vector(abs(signed(a)));
end rtl;
