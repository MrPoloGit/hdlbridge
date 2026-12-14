entity e is
  port (a : in std_logic_vector(7 downto 0);
        n : in std_logic_vector(2 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
begin
  y <= std_logic_vector(rotate_left(unsigned(a), to_integer(unsigned(n))));
end rtl;
