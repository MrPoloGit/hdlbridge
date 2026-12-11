entity e is end e;
architecture rtl of e is
begin
  process is
  begin
    wait until rising_edge(clk);
    y <= '1';
  end process;
end rtl;
