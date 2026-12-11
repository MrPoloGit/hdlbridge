library ieee;
use ieee.std_logic_1164.all;
use work.my_pkg.all;

entity mem is
    port (
        clk  : in std_logic;
        data : in std_logic_vector(DATA_WIDTH - 1 downto 0);
        addr : in std_logic_vector(ADDR_WIDTH - 1 downto 0);
        q    : out std_logic_vector(DATA_WIDTH - 1 downto 0)
    );
end entity mem;

architecture rtl of mem is
    signal q_i : std_logic_vector(DATA_WIDTH - 1 downto 0);
begin
    process (clk)
    begin
        if rising_edge(clk) then
            q_i <= data;
        end if;
    end process;

    q <= q_i;
end architecture rtl;
