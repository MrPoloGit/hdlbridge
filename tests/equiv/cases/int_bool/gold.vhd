-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity int_bool is
    generic (
        ADD_ONE : boolean := true
    );
    port (
        a : in  std_logic_vector(7 downto 0);
        y : out std_logic
    );
end entity int_bool;

architecture rtl of int_bool is
    function bump(n : integer; inc : boolean) return integer is
        variable r : integer;
    begin
        if inc then
            r := n + 1;
        else
            r := n;
        end if;
        return r;
    end function bump;
begin
    y <= '1' when bump(to_integer(unsigned(a)), ADD_ONE) > 128 else '0';
end architecture rtl;
