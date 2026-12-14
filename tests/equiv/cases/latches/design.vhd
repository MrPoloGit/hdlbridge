library ieee;
use ieee.std_logic_1164.all;

entity latches is
    port (
        gate : in  std_logic;
        sel  : in  std_logic;
        d    : in  std_logic_vector(3 downto 0);
        held : out std_logic_vector(3 downto 0);
        full : out std_logic_vector(3 downto 0)
    );
end entity latches;

architecture rtl of latches is
    type words_t is array (1 downto 0) of std_logic_vector(3 downto 0);
    signal words : words_t;
begin
    keep: process (gate, d)
    begin
        if gate = '1' then
            held <= d;
        end if;
    end process;

    -- Every word is written whole before a part of it is refined: no latch.
    refine: process (d, sel)
    begin
        for i in 0 to 1 loop
            words(i) <= (others => '0');
            if sel = '1' then
                words(i)(1 downto 0) <= d(1 downto 0);
            end if;
        end loop;
    end process;

    full <= words(0) or words(1);
end architecture rtl;
