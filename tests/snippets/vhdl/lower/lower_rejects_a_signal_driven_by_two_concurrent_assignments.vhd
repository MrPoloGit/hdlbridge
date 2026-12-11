entity e is
  port (a, b : in std_logic;
        q : out std_logic);
end e;
architecture rtl of e is
begin
  q <= a;
  q <= b;
end rtl;
