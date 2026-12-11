entity e is
  port (clk : in std_logic;
        q : out std_logic);
end e;
architecture rtl of e is
begin
  process (clk)
  begin
    if rising_edge(clk) then
      q <= '1';
    end if;
  end process;
  process (clk)
  begin
    if rising_edge(clk) then
      q <= '0';
    end if;
  end process;
end rtl;
