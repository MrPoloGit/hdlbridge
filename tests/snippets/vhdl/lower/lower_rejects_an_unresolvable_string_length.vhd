entity e is
  port (y : out std_logic);
end e;
architecture rtl of e is
  function f(d : std_ulogic_vector(7 downto 0)) return character is
    variable v : string(1 to d'length/4);
  begin
    v(1) := 'x';
    return v(1);
  end function f;
begin
  y <= '1';
end rtl;
