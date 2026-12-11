entity e is
  port (a : in std_logic_vector(7 downto 0);
        y : out std_logic);
end e;
architecture rtl of e is
  signal hex : string(1 to 2);

  function to_hexchar_f(d : std_ulogic_vector(3 downto 0)) return character is
    variable hex_v : string(1 to 16);
  begin
    hex_v := "0123456789abcdef";
    if ((d(0) /= '0') and (d(0) /= '1')) or
       ((d(1) /= '0') and (d(1) /= '1')) or
       ((d(2) /= '0') and (d(2) /= '1')) or
       ((d(3) /= '0') and (d(3) /= '1')) then
      return '?';
    else
      return hex_v(to_integer(unsigned(d)) + 1);
    end if;
  end function to_hexchar_f;

  function to_hexstring_f(d : std_ulogic_vector) return string is
    variable v : string(1 to d'length/4);
  begin
    for i in 0 to (d'length/4)-1 loop
      v(i+1) := to_hexchar_f(d(d'high-(i*4) downto (d'high-(i*4))-3));
    end loop;
    return v;
  end function to_hexstring_f;
begin
  hex <= to_hexstring_f(a);
  y <= '1';
end rtl;
