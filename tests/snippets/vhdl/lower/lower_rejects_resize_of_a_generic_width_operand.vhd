entity e is
  generic (WIDTH : integer := 8);
  port (x : in std_logic_vector(WIDTH - 1 downto 0);
        y : out std_logic_vector(15 downto 0));
end e;
architecture rtl of e is
begin
  y <= std_logic_vector(resize(unsigned(x), 16));
end rtl;
