entity e is end e;
architecture rtl of e is
begin
  gen1 : if WIDTH > 16 generate
    y <= a;
  end generate gen1;
end rtl;
