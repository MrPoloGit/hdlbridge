entity e is
  port (a : in std_logic);
end e;
architecture rtl of e is
begin
  assert a = '1' severity failure;
end rtl;
