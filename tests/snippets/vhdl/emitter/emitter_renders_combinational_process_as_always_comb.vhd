entity e is
  port (a, b : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  process (a, b) is
  begin
    y <= a and b;
  end process;
end rtl;
