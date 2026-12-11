-- Same design as design_sub.vhd and design.vhd combined into one file
-- (EQY's gold side reads exactly one VHDL file), the only difference
-- being the library clause GHDL needs to resolve std_logic/
-- std_logic_vector that hdlbridge's own parser doesn't support yet
-- (packages are M4; see docs/PLAN.md). Keep this file's logic identical
-- to design_sub.vhd's and design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity sub is
    generic (
        WIDTH : integer := 8
    );
    port (
        clk : in  std_logic;
        d   : in  std_logic_vector(WIDTH - 1 downto 0);
        q   : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity sub;

architecture rtl of sub is
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            q <= d;
        end if;
    end process;
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;

entity explicit_arch is
    port (
        clk  : in  std_logic;
        din  : in  std_logic_vector(15 downto 0);
        dout : out std_logic_vector(15 downto 0)
    );
end entity explicit_arch;

architecture rtl of explicit_arch is
    signal mid : std_logic_vector(15 downto 0);
begin
    u1 : entity work.sub(rtl)
        generic map (WIDTH => 16)
        port map (clk => clk, d => din, q => mid);

    u2 : entity work.sub(rtl)
        generic map (WIDTH => 16)
        port map (clk, mid, dout);
end architecture rtl;
