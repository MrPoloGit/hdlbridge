entity instances is
    port (
        clk  : in  std_logic;
        din  : in  std_logic_vector(15 downto 0);
        dout : out std_logic_vector(15 downto 0)
    );
end entity instances;

architecture rtl of instances is
    signal mid : std_logic_vector(15 downto 0);
begin
    u1 : entity work.sub
        generic map (WIDTH => 16)
        port map (clk => clk, d => din, q => mid);

    u2 : entity work.sub
        generic map (WIDTH => 16)
        port map (clk, mid, dout);
end architecture rtl;
