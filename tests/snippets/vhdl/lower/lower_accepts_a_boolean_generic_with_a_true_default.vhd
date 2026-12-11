entity e is
  generic (ENABLE_FOO : boolean := true);
  port (a : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  y <= a;
end rtl;
