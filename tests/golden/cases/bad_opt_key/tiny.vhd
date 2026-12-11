entity tiny is
  port (a : in std_logic; q : out std_logic);
end tiny;

architecture rtl of tiny is
begin
  q <= a;
end rtl;
