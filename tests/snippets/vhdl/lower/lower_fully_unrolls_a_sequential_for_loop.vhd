entity e is
  port (n : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  signal w : natural;
  function index_size_f(n : natural) return natural is
  begin
    for i in 0 to 3 loop
      if ((2**i) >= n) then
        return i;
      end if;
    end loop;
    return 4;
  end function index_size_f;
begin
  y <= n;
  w <= index_size_f(to_integer(unsigned(n)));
end rtl;
