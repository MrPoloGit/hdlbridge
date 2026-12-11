entity e is
  generic (WIDTH : integer := 4);
  port (y : out std_logic);
end e;
architecture rtl of e is
begin
  gen1 : if WIDTH > 16 generate
    y <= '1';
  else generate
    y <= '0';
  end generate gen1;
end rtl;
