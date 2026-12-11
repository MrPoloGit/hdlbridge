entity e is end e;
architecture rtl of e is
begin
  b1 : block (sel = '1') is
  begin
    y <= s;
  end block b1;
  z <= s;
end rtl;
