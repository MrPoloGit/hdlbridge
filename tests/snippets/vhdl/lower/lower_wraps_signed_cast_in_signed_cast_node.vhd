entity e is
  port (a : in std_logic_vector(3 downto 0);
        y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  y <= std_logic_vector(signed(a) + 1);
end rtl;
