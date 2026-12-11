entity e is
  port (sig : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
begin
  gen1 : for i in 0 to 7 generate
    y(i) <= sig(i);
  end generate gen1;
end rtl;
