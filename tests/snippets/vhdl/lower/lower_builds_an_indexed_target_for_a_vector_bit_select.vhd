entity e is
  port (i : in std_logic_vector(2 downto 0));
end e;
architecture rtl of e is
  signal vec : std_logic_vector(7 downto 0);
begin
  vec(to_integer(unsigned(i))) <= '1';
end rtl;
