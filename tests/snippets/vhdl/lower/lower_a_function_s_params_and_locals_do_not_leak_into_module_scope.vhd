entity e is
  port (a, b : in std_logic_vector(3 downto 0); q : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  function my_max(a, b : std_logic_vector(3 downto 0)) return std_logic_vector(3 downto 0) is
  begin
    if a > b then
      return a;
    else
      return b;
    end if;
  end function my_max;
begin
  q <= my_max(a, b);
end rtl;
