entity e is end e;
architecture rtl of e is
begin
  y <= a when sel = '1' else b when busy = '1' else c;
end rtl;
