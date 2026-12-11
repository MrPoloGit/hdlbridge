entity e is
  port (a : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  function first_half_ones_f(a : std_logic_vector(7 downto 0)) return std_logic_vector(3 downto 0) is
    variable v : std_logic_vector(7 downto 0);
  begin
    v := a;
    for i in 0 to (8/2)-1 loop
      v(i) := '1';
    end loop;
    return v(3 downto 0);
  end function first_half_ones_f;
begin
  y <= first_half_ones_f(a);
end rtl;
