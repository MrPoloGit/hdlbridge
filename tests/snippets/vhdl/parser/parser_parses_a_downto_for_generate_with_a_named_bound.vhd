entity e is end e;
architecture rtl of e is
begin
  gen1 : for i in DEPTH - 1 downto 0 generate
    y(i) <= mem(i);
  end generate gen1;
end rtl;
