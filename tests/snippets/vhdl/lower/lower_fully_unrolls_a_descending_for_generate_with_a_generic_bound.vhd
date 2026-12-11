entity e is
  generic (WIDTH : integer := 3);
  port (sig : in std_logic_vector(WIDTH - 1 downto 0);
        y : out std_logic_vector(WIDTH - 1 downto 0));
end e;
architecture rtl of e is
begin
  gen1 : for i in WIDTH - 1 downto 0 generate
    y(i) <= sig(i);
  end generate gen1;
end rtl;
