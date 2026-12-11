entity e is
  port (clk : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  process is
  begin
    wait until rising_edge(clk);
    y <= not y;
  end process;
end rtl;
