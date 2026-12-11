entity e is
  port (a : in std_logic_vector(7 downto 0);
        b : in std_logic_vector(3 downto 0);
        y8 : out std_logic;
        y4 : out std_logic);
end e;
architecture rtl of e is
  function or_reduce_f(d : std_ulogic_vector) return std_ulogic is
    variable v : std_ulogic;
  begin
    v := '0';
    for i in d'range loop
      v := v or d(i);
    end loop;
    return v;
  end function or_reduce_f;
begin
  y8 <= or_reduce_f(a);
  y4 <= or_reduce_f(b);
end rtl;
