entity e is
  port (a : in std_logic;
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  function ambiguous_f(d : std_ulogic; m, n : natural) return std_ulogic_vector is
    variable v : std_ulogic_vector(m-1 downto 0);
  begin
    v := (others => d);
    return v;
  end function ambiguous_f;
begin
  y <= ambiguous_f(a, 8, 8);
end rtl;
