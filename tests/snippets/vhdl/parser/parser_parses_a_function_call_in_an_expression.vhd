entity e is end e;
architecture rtl of e is
  function identity(x : std_logic) return std_logic is
  begin
    return x;
  end function identity;
begin
  y <= identity(a);
end rtl;
