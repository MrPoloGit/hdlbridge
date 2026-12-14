entity e is
  port (y : out integer);
end e;

architecture rtl of e is
  function f(n : integer) return integer is
    variable acc : integer := 5;
  begin
    acc := acc + n;
    return acc;
  end function;
begin
  y <= f(1);
end rtl;
