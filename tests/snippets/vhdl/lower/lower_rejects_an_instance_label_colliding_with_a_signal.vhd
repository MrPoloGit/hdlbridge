entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(7 downto 0));
end top;
architecture rtl of top is
  signal u1 : std_logic;
begin
  u1 : entity work.sub port map (clk => clk, d => din, q => dout);
end rtl;
