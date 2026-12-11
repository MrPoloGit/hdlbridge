entity e is
  port (a : in std_logic_vector(7 downto 0);
        y1, y2 : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
begin
  y1 <= std_logic_vector(shift_right(unsigned(a), 2));
  y2 <= std_logic_vector(shift_right(signed(a), 2));
end rtl;
