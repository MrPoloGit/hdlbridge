entity e is
  port (p, q : in std_logic_vector(3 downto 0); y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  function my_max(x, z : std_logic_vector(3 downto 0)) return std_logic_vector(3 downto 0) is
    variable r : std_logic_vector(3 downto 0);
  begin
    if x > z then
      r := x;
    else
      r := z;
    end if;
    return r;
  end function my_max;
begin
  y <= my_max(p, q);
end rtl;
