-- Copyright line of the file
library ieee;
use ieee.std_logic_1164.all;

-- What the entity does
entity e is
    generic (
        W : natural := 4 -- width
    );
    port (
        -- clocking
        clk, rst : in  std_logic; -- both
        d        : in  std_logic_vector(W-1 downto 0); -- data in
        q        : out std_logic_vector(W-1 downto 0)
    );
end entity;

-- How it does it
architecture rtl of e is
    constant ZERO : std_logic := '0'; -- a constant
    /* a block comment
       over two lines */
    signal r : std_logic_vector(W-1 downto 0);
    -- synopsys sync_set_reset rst
    signal s : std_logic;
begin
    -- the register
    process (clk)
    begin
        -- before the clock test
        if rising_edge(clk) then
            -- reset first
            if rst = '1' then -- active high
                r <= (others => '0');
            -- hold on the other bit
            elsif d(0) = '1' then
                r <= r;
            else -- load
                r <= d; -- the data
            end if;
            case d(1) is
                -- low
                when '0' => s <= ZERO;
                when others => s <= '1'; -- high
            end case;
        end if;
    end process;

    q <= r; -- out
end architecture;
