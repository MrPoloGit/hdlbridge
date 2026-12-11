entity e is
  port (y : out string(1 to 4));
end e;
architecture rtl of e is
begin
  y <= "abcd";
end rtl;
