entity e is
  generic (WIDTH : integer := 16);
  port (y : out std_logic);
end e;
architecture rtl of e is
begin
  gen1 : if WIDTH > 16 generate
    y <= '1';
  elsif WIDTH > 8 generate
    y <= '0';
  else generate
    y <= 'Z';
  end generate gen1;
end rtl;
