entity e is
  port (a, b : in std_logic;
        y : out std_logic_vector(1 downto 0));
end e;
architecture rtl of e is
begin
  y <= a & b;
end rtl;
