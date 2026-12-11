library ieee;
use ieee.std_logic_1164.all;
use work.mem_pkg.all;

entity mem is
    port (
        clk  : in  std_logic;
        addr : in  std_logic_vector(ADDR_WIDTH - 1 downto 0);
        data : in  std_logic_vector(7 downto 0);
        q    : out std_logic_vector(7 downto 0)
    );
end entity mem;

architecture rtl of mem is
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            q <= data;
        end if;
    end process;
end architecture rtl;
