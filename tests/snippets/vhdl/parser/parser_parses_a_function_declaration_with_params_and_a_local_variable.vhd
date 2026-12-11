entity e is end e;
architecture rtl of e is
  function my_max(x, y : std_logic_vector(3 downto 0)) return std_logic_vector(3 downto 0) is
    variable r : std_logic_vector(3 downto 0);
  begin
    if x > y then
      r := x;
    else
      r := y;
    end if;
    return r;
  end function my_max;
begin
end rtl;
