-- Same design as design.vhd, plus the library clauses GHDL needs. Keep
-- this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity arith is
    port (
        a    : in  std_logic_vector(7 downto 0);
        b    : in  std_logic_vector(7 downto 0);
        prod : out std_logic_vector(15 downto 0);
        quot : out std_logic_vector(7 downto 0);
        modv : out std_logic_vector(7 downto 0);
        remv : out std_logic_vector(7 downto 0);
        wide : out std_logic_vector(11 downto 0);
        negv : out std_logic_vector(7 downto 0)
    );
end arith;

architecture rtl of arith is
begin
    prod <= std_logic_vector(unsigned(a) * unsigned(b));
    quot <= std_logic_vector(unsigned(a) / unsigned(b));
    modv <= std_logic_vector(signed(a) mod signed(b));
    remv <= std_logic_vector(signed(b) rem signed(a));
    wide <= std_logic_vector(resize(signed(a), 12));
    negv <= std_logic_vector(-signed(a));
end rtl;
