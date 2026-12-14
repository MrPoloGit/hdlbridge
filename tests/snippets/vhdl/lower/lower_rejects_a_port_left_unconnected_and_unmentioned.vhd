entity top is
  port (clk : in std_logic);
end top;
architecture rtl of top is
begin
  u1 : entity work.sub port map (clk => clk);
end rtl;
