entity e is end e;
architecture rtl of e is
begin
  process (clk)
  begin
    if rising_edge(clk) then
      ctrl.valid <= '1';
    end if;
  end process;
end rtl;
