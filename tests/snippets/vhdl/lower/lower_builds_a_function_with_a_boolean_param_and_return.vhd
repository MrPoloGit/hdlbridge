entity e is
  port (a : in std_logic_vector(7 downto 0);
        y : out std_logic);
end e;
architecture rtl of e is
  function is_nonzero(n : integer; flag : boolean) return boolean is
  begin
    if n /= 0 and flag then
      return true;
    else
      return false;
    end if;
  end function is_nonzero;
begin
  y <= '1' when is_nonzero(to_integer(unsigned(a)), true) else '0';
end rtl;
