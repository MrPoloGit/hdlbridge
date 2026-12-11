entity e is end e;
architecture rtl of e is
begin
  process (sel)
  begin
    y <= a when sel = '1' else b;
  end process;
end rtl;
