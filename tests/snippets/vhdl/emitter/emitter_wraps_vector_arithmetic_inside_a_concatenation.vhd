entity e is
  port (a : in unsigned(3 downto 0); y : out unsigned(7 downto 0));
end e;
architecture rtl of e is
begin
  y <= "1010" & (a + 1);
end rtl;
