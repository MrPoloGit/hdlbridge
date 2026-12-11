entity e is
  port (a : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  function bit_rev_f(d : std_ulogic_vector) return std_ulogic_vector is
    variable r : std_ulogic_vector(d'length-1 downto 0);
  begin
    for i in 0 to d'length-1 loop
      r((d'length-1)-i) := d(d'low + i);
    end loop;
    return r;
  end function bit_rev_f;
begin
  y <= bit_rev_f(a);
end rtl;
