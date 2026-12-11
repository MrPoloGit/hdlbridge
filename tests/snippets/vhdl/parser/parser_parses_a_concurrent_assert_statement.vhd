entity e is end e;
architecture rtl of e is
begin
  assert a = '1' report "a must be high" severity failure;
end rtl;
