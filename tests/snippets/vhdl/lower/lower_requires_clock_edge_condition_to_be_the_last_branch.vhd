entity e is
  port (clk : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  process (clk) is
  begin
    if rising_edge(clk) then
      y <= '1';
    else
      y <= '0';
    end if;
  end process;
end rtl;
