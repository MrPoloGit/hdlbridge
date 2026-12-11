entity e is
  port (a, b, c, d : in std_logic);
end e;
architecture rtl of e is
begin
  assert a = '1' report "n" severity note;
  assert b = '1' report "w" severity warning;
  assert c = '1' report "e" severity error;
  assert d = '1' report "f" severity failure;
end rtl;
