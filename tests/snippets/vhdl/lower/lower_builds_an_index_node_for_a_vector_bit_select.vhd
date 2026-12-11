entity e is
  port (sel : in std_logic_vector(2 downto 0); y : out std_logic);
end e;
architecture rtl of e is
  signal vec : std_logic_vector(7 downto 0);
begin
  y <= vec(to_integer(unsigned(sel)));
end rtl;
