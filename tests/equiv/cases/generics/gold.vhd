-- Same design as design.vhd, the only difference being the library
-- clause GHDL needs to resolve std_logic/std_logic_vector that
-- hdlbridge's own parser doesn't support yet (packages are M4; see
-- docs/PLAN.md). Keep this file's logic identical to design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity generics is
    generic (
        WIDTH : integer := 8
    );
    port (
        clk : in  std_logic;
        rst : in  std_logic;
        en  : in  std_logic;
        d   : in  std_logic_vector(WIDTH - 1 downto 0);
        q   : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity generics;

architecture rtl of generics is
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            if rst = '1' then
                q <= (others => '0');
            elsif en = '1' then
                q <= d;
            end if;
        end if;
    end process;
end architecture rtl;
