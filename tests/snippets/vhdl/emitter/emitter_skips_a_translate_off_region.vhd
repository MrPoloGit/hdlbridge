entity e is
  port (a : in bit; y, z : out bit);
end e;
architecture rtl of e is
begin
  y <= a;
  -- pragma translate_off
  z <= a;
  -- pragma translate_on
end rtl;
