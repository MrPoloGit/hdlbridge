-- Same design as design.vhd, the only difference being the library
-- clauses GHDL needs to resolve std_logic/numeric_std that hdlbridge's
-- own parser doesn't support yet (packages are M4; see docs/PLAN.md).
-- Keep this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity counter is
    port (
        clk : in std_logic;
        rst : in std_logic;
        count : out std_logic_vector(3 downto 0)
    );
end entity counter;

architecture rtl of counter is
    signal count_i : std_logic_vector(3 downto 0);
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            if rst = '1' then
                count_i <= (others => '0');
            else
                count_i <= std_logic_vector(unsigned(count_i) + 1);
            end if;
        end if;
    end process;

    count <= count_i;
end architecture rtl;
