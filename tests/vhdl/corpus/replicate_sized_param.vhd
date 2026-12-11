entity e is
  port (a : in std_logic;
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  function replicate_f(d : std_ulogic; n : natural) return std_ulogic_vector is
    variable v : std_ulogic_vector(n-1 downto 0);
  begin
    v := (others => d);
    return v;
  end function replicate_f;
begin
  y <= replicate_f(a, 8);
end rtl;
