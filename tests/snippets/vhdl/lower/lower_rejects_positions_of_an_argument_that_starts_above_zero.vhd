entity e is
  port (a : in bit_vector(7 downto 4); y : out bit_vector(3 downto 0));
end e;
architecture rtl of e is
  function f(x : bit_vector) return bit_vector is
    variable r : bit_vector(3 downto 0) := "0000";
  begin
    for i in x'range loop
      r(i) := x(i);
    end loop;
    return r;
  end function;
begin
  y <= f(a);
end rtl;
