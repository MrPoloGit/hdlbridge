entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(1 downto 0));
end top;
architecture rtl of top is
begin
  gen1 : for i in 0 to 1 generate
    u : entity work.sub
      generic map (WIDTH => 1)
      port map (clk => clk, d => din(i), q => dout(i));
  end generate gen1;
end rtl;
