entity e is end e;
architecture rtl of e is
begin
  process is
  begin
    assert a = '1' report "a must be high" severity warning;
  end process;
end rtl;
