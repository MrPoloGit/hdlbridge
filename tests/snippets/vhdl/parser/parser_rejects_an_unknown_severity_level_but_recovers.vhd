entity e is end e;
architecture rtl of e is
begin
  process is
  begin
    assert a = '1' severity bogus;
  end process;
  y <= a;
end rtl;
