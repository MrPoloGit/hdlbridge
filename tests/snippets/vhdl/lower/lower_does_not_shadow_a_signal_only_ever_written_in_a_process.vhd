entity e is
  port (a : in std_logic);
end e;
architecture rtl of e is
  signal s : std_logic;
begin
  process (a) is
  begin
    s <= a;
  end process;
end rtl;
