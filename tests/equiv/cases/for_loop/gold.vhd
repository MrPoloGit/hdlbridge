-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity for_loop is
    port (
        n : in  std_logic_vector(7 downto 0);
        y : out std_logic
    );
end entity for_loop;

architecture rtl of for_loop is
    function index_size_f(n : natural) return natural is
    begin
        for i in 0 to 7 loop
            if ((2**i) >= n) then
                return i;
            end if;
        end loop;
        return 8;
    end function index_size_f;
begin
    y <= '1' when index_size_f(to_integer(unsigned(n))) >= 4 else '0';
end architecture rtl;
