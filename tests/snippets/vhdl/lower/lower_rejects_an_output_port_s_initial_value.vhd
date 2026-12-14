entity e is
  port (q : out std_logic := '0');
end e;
architecture rtl of e is
begin
  q <= '1';
end rtl;
