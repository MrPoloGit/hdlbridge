entity e is end e;
architecture rtl of e is
begin
  gen1 : for i in 0 to 3 generate
    assert i < 4;
  end generate gen1;
end rtl;
