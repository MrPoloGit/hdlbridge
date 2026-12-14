entity e is
    port (
        clk : in  std_logic;
        a   : in  std_logic_vector(1 downto 0);
        q   : out std_logic_vector(3 downto 0)
    );
end entity;

architecture rtl of e is
begin
    process (clk)
    begin
        if rising_edge(clk) then
            q(to_integer(unsigned(a))) <= '1';
        end if;
    end process;
end architecture;
