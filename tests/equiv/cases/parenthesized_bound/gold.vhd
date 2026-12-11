-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity parenthesized_bound is
    port (
        a : in  std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0)
    );
end entity parenthesized_bound;

architecture rtl of parenthesized_bound is
    function bit_from_nibble_f(d : std_ulogic_vector(3 downto 0)) return std_ulogic is
    begin
        return d(0) xor d(1) xor d(2) xor d(3);
    end function bit_from_nibble_f;

    function parity_per_nibble_f(d : std_ulogic_vector) return std_ulogic_vector is
        variable v : std_ulogic_vector(d'length-1 downto 0);
    begin
        v := (others => '0');
        for i in 0 to (d'length/4)-1 loop
            v(i) := bit_from_nibble_f(d(d'high-(i*4) downto (d'high-(i*4))-3));
        end loop;
        return v;
    end function parity_per_nibble_f;
begin
    y <= parity_per_nibble_f(a);
end architecture rtl;
