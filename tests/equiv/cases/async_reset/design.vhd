library ieee;
use ieee.std_logic_1164.all;

entity async_reset is
    port (
        clk   : in  std_logic;
        rstn  : in  std_logic;
        en    : in  std_logic;
        d     : in  std_logic_vector(3 downto 0);
        q     : out std_logic_vector(3 downto 0);
        clear : in  std_logic;
        flag  : out std_logic
    );
end entity async_reset;

architecture rtl of async_reset is
begin
    -- the reset is in the sensitivity list
    registers : process (rstn, clk)
    begin
        if rstn = '0' then
            q <= (others => '0');
        elsif rising_edge(clk) then
            if en = '1' then
                q <= d;
            end if;
        end if;
    end process registers;

    -- it is not: synthesis still treats it as asynchronous
    toggle : process (clk)
    begin
        if clear = '1' then
            flag <= '0';
        elsif rising_edge(clk) then
            flag <= en;
        end if;
    end process toggle;
end architecture rtl;
