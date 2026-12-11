entity counter is
    port (
        clk : in std_logic;
        rst : in std_logic;
        count : out std_logic_vector(3 downto 0)
    );
end entity counter;

architecture rtl of counter is
    signal count_i : std_logic_vector(3 downto 0);
begin
    process (clk) is
    begin
        if rst = '1' then
            count_i <= (others => '0');
        elsif rising_edge(clk) then
            count_i <= std_logic_vector(unsigned(count_i) + 1);
        end if;
    end process;

    count <= count_i;
end architecture rtl;
