-- Same design as design_sub.vhd and design.vhd combined into one file
-- (EQY's gold side reads exactly one VHDL file), the only difference
-- being the library clause GHDL needs to resolve std_logic that
-- hdlbridge's own parser doesn't support yet (packages are M4; see
-- docs/PLAN.md). Keep this file's logic identical to design_sub.vhd's
-- and design.vhd's.
library ieee;
use ieee.std_logic_1164.all;

entity generate_block_sub is
    port (
        clk : in  std_logic;
        d   : in  std_logic;
        q   : out std_logic
    );
end entity generate_block_sub;

architecture rtl of generate_block_sub is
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

entity generate_block is
    generic (
        WIDTH : integer := 4
    );
    port (
        clk  : in  std_logic;
        din  : in  std_logic_vector(WIDTH - 1 downto 0);
        dout : out std_logic_vector(WIDTH - 1 downto 0);
        ext  : out std_logic
    );
end entity generate_block;

architecture rtl of generate_block is
    component generate_block_sub is
        port (
            clk : in  std_logic;
            d   : in  std_logic;
            q   : out std_logic
        );
    end component generate_block_sub;

    signal ext_i : std_logic;
begin
    gen1 : for i in 0 to WIDTH - 1 generate
        u : component generate_block_sub port map (clk => clk, d => din(i), q => dout(i));
    end generate gen1;

    gen2 : if WIDTH > 2 generate
        ext_i <= '1';
    else generate
        ext_i <= '0';
    end generate gen2;

    blk1 : block is
    begin
        ext <= ext_i;
    end block blk1;
end architecture rtl;
