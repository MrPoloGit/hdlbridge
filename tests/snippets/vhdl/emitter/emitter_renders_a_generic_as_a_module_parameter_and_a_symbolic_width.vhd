entity e is
  generic (WIDTH : integer := 8);
  port (x : in std_logic_vector(WIDTH - 1 downto 0);
        y : out std_logic_vector(WIDTH - 1 downto 0));
end e;
architecture rtl of e is
begin
  y <= x;
end rtl;
