entity e is
  port (clk : in std_logic);
end e;
architecture rtl of e is
  signal count : std_logic;
begin
  process (clk)
    variable count : std_logic;
  begin
  end process;
end rtl;
