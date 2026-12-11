entity e is
  port (a, b : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
begin
  y <= std_logic_vector(signed(a) mod signed(b));
end rtl;
