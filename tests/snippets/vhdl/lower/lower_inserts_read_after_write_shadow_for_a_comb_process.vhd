entity e is
  port (a : in std_logic;
        y : out std_logic);
end e;
architecture rtl of e is
  signal s : std_logic;
begin
  process (a, s) is
  begin
    s <= a;
    y <= s;
  end process;
end rtl;
