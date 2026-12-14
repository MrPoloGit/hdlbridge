entity e is
  port (a : in bit_vector(7 downto 4); y : out bit);
end e;
architecture rtl of e is
begin
  y <= a(7);
end rtl;
