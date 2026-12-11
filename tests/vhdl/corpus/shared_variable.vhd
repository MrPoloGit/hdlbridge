entity ram_demo is
    port (
        clk   : in  std_logic;
        we    : in  std_logic;
        waddr : in  std_logic_vector(1 downto 0);
        wdata : in  std_logic_vector(7 downto 0);
        raddr : in  std_logic_vector(1 downto 0);
        q     : out std_logic_vector(7 downto 0)
    );
end entity ram_demo;

architecture rtl of ram_demo is
    type ram_t is array (0 to 3) of std_logic_vector(7 downto 0);
    shared variable ram : ram_t := (others => "00000000");
begin
    process (clk) is
    begin
        if rising_edge(clk) then
            if we = '1' then
                ram(to_integer(unsigned(waddr))) := wdata;
            end if;
        end if;
    end process;

    process (clk) is
    begin
        if rising_edge(clk) then
            q <= ram(to_integer(unsigned(raddr)));
        end if;
    end process;
end architecture rtl;
