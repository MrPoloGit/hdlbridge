entity e is
  port (clk : in std_logic; a : in std_logic);
end e;
architecture rtl of e is
begin
  process (clk) is
  begin
    if rising_edge(clk) then
      assert a = '1' report "a must be high" severity warning;
    end if;
  end process;
end rtl;
