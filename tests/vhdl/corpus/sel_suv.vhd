entity sel_suv is
  port (sel : in std_logic;
        a : in std_logic_vector(7 downto 0);
        b : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end sel_suv;
architecture rtl of sel_suv is
  function sel_suv_f(c : boolean; t, f : std_ulogic_vector) return std_ulogic_vector is
  begin
    if c then
      return t;
    else
      return f;
    end if;
  end function sel_suv_f;
begin
  y <= sel_suv_f(sel = '1', a, b);
end rtl;
