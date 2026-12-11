entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(7 downto 0));
end top;
architecture rtl of top is
begin
  u1 : entity work.sub port map (clk => clk, d => din, d => dout, q => dout);
end rtl;
