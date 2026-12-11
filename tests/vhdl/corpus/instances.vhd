entity sub is
    generic (
        WIDTH : integer := 8
    );
    port (
        clk : in  std_logic;
        d   : in  std_logic_vector(WIDTH - 1 downto 0);
        q   : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity sub;

architecture rtl of sub is
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            q <= d;
        end if;
    end process;
end architecture rtl;

entity top is
    port (
        clk  : in  std_logic;
        din  : in  std_logic_vector(15 downto 0);
        dout : out std_logic_vector(15 downto 0)
    );
end entity top;

architecture rtl of top is
    signal mid : std_logic_vector(15 downto 0);
begin
    u1 : entity work.sub
        generic map (WIDTH => 16)
        port map (clk => clk, d => din, q => mid);

    u2 : entity work.sub
        generic map (WIDTH => 16)
        port map (clk, mid, dout);
end architecture rtl;
