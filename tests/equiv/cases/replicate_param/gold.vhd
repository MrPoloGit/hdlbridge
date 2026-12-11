-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity replicate_param is
    port (
        bit_in : in  std_logic;
        y8     : out std_logic_vector(7 downto 0);
        y4     : out std_logic_vector(3 downto 0)
    );
end entity replicate_param;

architecture rtl of replicate_param is
    function replicate_f(d : std_ulogic; n : natural) return std_ulogic_vector is
        variable v : std_ulogic_vector(n-1 downto 0);
    begin
        v := (others => d);
        return v;
    end function replicate_f;
begin
    y8 <= replicate_f(bit_in, 8);
    y4 <= replicate_f(bit_in, 4);
end architecture rtl;
