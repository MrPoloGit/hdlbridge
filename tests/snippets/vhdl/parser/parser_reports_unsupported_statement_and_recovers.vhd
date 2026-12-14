entity e is end e;
architecture rtl of e is
begin
  y <= a;
  process is begin
    with a select b <= c when others;
  end process;
  z <= b;
end rtl;
