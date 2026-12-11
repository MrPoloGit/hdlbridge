entity e is
  port (a : in std_ulogic_vector(3 downto 0);
        b : in std_ulogic;
        y : out std_ulogic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  y <= a when b = '1' else (others => '0');
end rtl;
