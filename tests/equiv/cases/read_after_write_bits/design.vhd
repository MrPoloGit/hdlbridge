-- A default, then reads of single bits, then the real assignment: every read sees
-- what the signal ends up holding, not the default.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity read_after_write_bits is
    port (
        d   : in  std_logic_vector(3 downto 0);
        sel : in  std_logic_vector(0 downto 0);
        en  : in  std_logic;
        y1  : out std_logic;
        y2  : out std_logic;
        y3  : out std_logic;
        y4  : out std_logic_vector(1 downto 0);
        y5  : out std_logic
    );
end entity;

architecture rtl of read_after_write_bits is
    signal q : std_logic_vector(1 downto 0);
    signal s : std_logic_vector(0 downto 0);
begin
    process (all) begin
        q <= "00";
        s <= "0";

        y1 <= '0';
        if q(0) = '1' then
            y1 <= '1';
        end if;
        y2 <= q(1) and en;
        y3 <= q(to_integer(unsigned(sel))) xor en;
        y4 <= q(0) & d(to_integer(unsigned(s)) + 2);
        case q(1) is
            when '1' => y5 <= en;
            when others => y5 <= '0';
        end case;

        q <= d(1 downto 0);
        s <= sel;
    end process;
end architecture;
