entity e is
  port (a : in bit_vector(7 downto 0); y : out bit_vector(1 downto 0));
end e;

architecture rtl of e is
begin
  y <= a(7 downto 4)(1 downto 0);
end rtl;
