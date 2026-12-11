entity e is end e;
architecture rtl of e is
begin
  p1: process (a, b) is
  begin
    y <= a & b;
  end process p1;
end rtl;
