entity two_arch is
  port (a : in std_logic; q : out std_logic);
end two_arch;

architecture rtl1 of two_arch is
begin
  q <= a;
end rtl1;

architecture rtl2 of two_arch is
begin
  q <= not a;
end rtl2;
