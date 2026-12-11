entity e is
  port (p : in std_logic_vector(3 downto 0); y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  function identity(x : std_logic_vector(3 downto 0)) return std_logic_vector(3 downto 0) is
  begin
    return x;
  end function identity;
begin
  y <= identity(p, p);
end rtl;
