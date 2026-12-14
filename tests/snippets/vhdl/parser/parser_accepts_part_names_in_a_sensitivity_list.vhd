entity e is end e;
architecture rtl of e is
begin
  process(ctrl.ir, irq(0), bus_i.addr(3 downto 0), a)
  begin
  end process;
end rtl;
