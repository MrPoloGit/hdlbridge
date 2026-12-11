library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity memory_init is
    port (
        clk  : in  std_logic;
        addr : in  std_logic_vector(1 downto 0);
        q    : out std_logic_vector(7 downto 0)
    );
end entity memory_init;

architecture rtl of memory_init is
    type rom_t is array (0 to 3) of std_logic_vector(7 downto 0);
    signal rom : rom_t := ("00000001", "00000010", "00000100", "00001000");
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            q <= rom(to_integer(unsigned(addr)));
        end if;
    end process;
end architecture rtl;
