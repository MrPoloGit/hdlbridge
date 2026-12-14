entity e is
  generic (WIDTH : natural := 8);
  port (a : in bit; y : out bit);
end e;
architecture rtl of e is
begin
  assert a = '1' report "width " & integer'image(WIDTH) severity note;
  y <= a;
end rtl;
