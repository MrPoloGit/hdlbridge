entity e is
  port (y : out std_logic);
end e;
architecture rtl of e is
  signal plain : std_logic_vector(7 downto 0);
begin
  y <= plain.data;
end rtl;
