entity e is
  port (a : in std_logic_vector(3 downto 0);
        b : in std_logic_vector(3 downto 0);
        y : out std_logic);
end e;
architecture rtl of e is
  function f(x : integer; p : integer) return integer is
  begin
    return x**p;
  end function f;
begin
  y <= '1' when f(to_integer(unsigned(a)), to_integer(unsigned(b))) > 0 else '0';
end rtl;
