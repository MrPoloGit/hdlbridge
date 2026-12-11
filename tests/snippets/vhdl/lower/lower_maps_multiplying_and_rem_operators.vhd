entity e is
  port (a, b : in std_logic_vector(3 downto 0);
        y1, y2, y3 : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  y1 <= std_logic_vector(unsigned(a) * unsigned(b));
  y2 <= std_logic_vector(unsigned(a) / unsigned(b));
  y3 <= std_logic_vector(signed(a) rem signed(b));
end rtl;
