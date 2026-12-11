-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity unconstrained_fn is
    port (
        a : in  std_logic_vector(7 downto 0);
        b : in  std_logic_vector(3 downto 0);
        y_or8  : out std_logic;
        y_or4  : out std_logic;
        y_rev8 : out std_logic_vector(7 downto 0);
        y_rev4 : out std_logic_vector(3 downto 0)
    );
end entity unconstrained_fn;

architecture rtl of unconstrained_fn is
    function or_reduce_f(d : std_ulogic_vector) return std_ulogic is
        variable v : std_ulogic;
    begin
        v := '0';
        for i in d'range loop
            v := v or d(i);
        end loop;
        return v;
    end function or_reduce_f;

    function bit_rev_f(d : std_ulogic_vector) return std_ulogic_vector is
        variable r : std_ulogic_vector(d'length-1 downto 0);
    begin
        for i in 0 to d'length-1 loop
            r((d'length-1)-i) := d(d'low + i);
        end loop;
        return r;
    end function bit_rev_f;
begin
    y_or8  <= or_reduce_f(a);
    y_or4  <= or_reduce_f(b);
    y_rev8 <= bit_rev_f(a);
    y_rev4 <= bit_rev_f(b);
end architecture rtl;
