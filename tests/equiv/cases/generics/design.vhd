entity generics is
    generic (
        WIDTH : integer := 8
    );
    port (
        clk : in  std_logic;
        rst : in  std_logic;
        en  : in  std_logic;
        d   : in  std_logic_vector(WIDTH - 1 downto 0);
        q   : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity generics;

architecture rtl of generics is
begin
    -- The clock edge is the *outer* condition, with the reset check
    -- nested inside it (see tests/equiv/cases/counter/design.vhd for why
    -- that distinction matters to this check specifically).
    process (clk) is
    begin
        if rising_edge(clk) then
            if rst = '1' then
                q <= (others => '0');
            elsif en = '1' then
                q <= d;
            end if;
        end if;
    end process;
end architecture rtl;
