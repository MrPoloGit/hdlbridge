entity e is end e;
architecture rtl of e is
begin
  process (clk)
  begin
    if rising_edge(clk) then
      mem(addr) <= din;
    end if;
  end process;
end rtl;
