entity e is
    port (
        clk, rst : in  std_logic;
        d        : in  std_logic_vector(3 downto 0);
        q        : out std_logic_vector(3 downto 0)
    );
end entity;

architecture rtl of e is
    signal q__next : std_logic;
begin
    process (clk, rst)
        variable t : std_logic_vector(3 downto 0);
    begin
        if rst = '1' then
            q <= "0000";
        elsif rising_edge(clk) then
            t := d;
            q <= t;
        end if;
    end process;
    q__next <= d(0);
end architecture;
