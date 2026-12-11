entity e is
  port (a : in std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  signal cnt : natural;
  function add_one(n : integer) return integer is
  begin
    return n + 1;
  end function add_one;
begin
  y <= a;
  cnt <= add_one(to_integer(unsigned(a)));
end rtl;
