entity e is
  port (a : in bit_vector(3 downto 0); y : out bit);
end e;
architecture rtl of e is
  function f(x : bit_vector) return bit is
    variable r : bit := '0';
  begin
    for i in x'range loop
      exit when x(i) = '1';
      r := not r;
    end loop;
    return r;
  end function;
begin
  y <= f(a);
end rtl;
