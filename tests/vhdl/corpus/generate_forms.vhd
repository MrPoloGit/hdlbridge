library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity generate_forms is
    generic (LANES : natural := 3);
    port (
        clk   : in  std_logic;
        clear : in  std_logic;
        we    : in  std_logic;
        addr  : in  std_logic_vector(1 downto 0);
        d     : in  std_logic_vector(3 downto 0);
        q     : out std_logic_vector(3 downto 0);
        lanes_o : out std_logic_vector(LANES-1 downto 0)
    );
end entity generate_forms;

architecture rtl of generate_forms is
    type bank_t is array (0 to 3) of std_logic_vector(3 downto 0);
    type pair_t is record
        words : bank_t;
        seen  : std_logic;
    end record;
    signal state : pair_t;
begin
    process (clk)
    begin
        if rising_edge(clk) then
            if clear = '1' then
                state.words <= (others => (others => '0'));
                state.seen <= '0';
            elsif we = '1' then
                state.words(to_integer(unsigned(addr))) <= d;
                state.seen <= '1';
            end if;
        end if;
    end process;
    q <= state.words(to_integer(unsigned(addr))) when state.seen = '1' else (others => '1');

    lane_gen: for i in 0 to LANES-1 generate
        signal bit_v : std_logic;
    begin
        bit_v <= d(i) xor we;
        lanes_o(i) <= bit_v;
    end generate;
end architecture rtl;
