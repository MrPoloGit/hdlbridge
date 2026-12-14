entity e is
  port (a : in std_logic := '0'; q : out std_logic);
end e;
architecture rtl of e is
begin
  q <= a;
end rtl;
