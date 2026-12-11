entity e is
  port (a : in std_logic;
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  function bad_f(d : std_ulogic) return std_ulogic_vector is
  begin
    return "0";
  end function bad_f;
begin
  y <= bad_f(a);
end rtl;
