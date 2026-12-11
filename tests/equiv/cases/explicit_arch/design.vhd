entity explicit_arch is
    port (
        clk  : in  std_logic;
        din  : in  std_logic_vector(15 downto 0);
        dout : out std_logic_vector(15 downto 0)
    );
end entity explicit_arch;

architecture rtl of explicit_arch is
    signal mid : std_logic_vector(15 downto 0);
begin
    -- Both instances select 'sub's architecture explicitly, by name --
    -- the feature this case exists to exercise -- rather than relying
    -- on this project's 'multi-arch: last' default (already covered by
    -- the plain "instances" case).
    u1 : entity work.sub(rtl)
        generic map (WIDTH => 16)
        port map (clk => clk, d => din, q => mid);

    u2 : entity work.sub(rtl)
        generic map (WIDTH => 16)
        port map (clk, mid, dout);
end architecture rtl;
