library ieee;
use ieee.std_logic_1164.all;

entity gf_stage is
    generic (REGISTERED : boolean; W : natural);
    port (
        clk : in  std_logic;
        d   : in  std_logic_vector(W-1 downto 0);
        q   : out std_logic_vector(W-1 downto 0)
    );
end entity gf_stage;

architecture rtl of gf_stage is
begin
    registered_gen: if REGISTERED generate
        signal held : std_logic_vector(W-1 downto 0);
    begin
        process (clk)
        begin
            if rising_edge(clk) then
                held <= d;
            end if;
        end process;
        q <= held;
    end generate;

    direct_gen: if not REGISTERED generate
        q <= not d;
    end generate;
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;

entity generate_instances is
    port (
        clk : in  std_logic;
        d   : in  std_logic_vector(3 downto 0);
        a   : out std_logic_vector(3 downto 0);
        b   : out std_logic_vector(3 downto 0)
    );
end entity generate_instances;

architecture rtl of generate_instances is
begin
    held_stage: entity work.gf_stage
        generic map (REGISTERED => true, W => 4)
        port map (clk => clk, d => d, q => a);

    inverted_stage: entity work.gf_stage
        generic map (REGISTERED => false, W => 4)
        port map (clk => clk, d => d, q => b);
end architecture rtl;
