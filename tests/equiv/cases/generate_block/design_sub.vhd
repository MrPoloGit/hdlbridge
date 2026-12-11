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
