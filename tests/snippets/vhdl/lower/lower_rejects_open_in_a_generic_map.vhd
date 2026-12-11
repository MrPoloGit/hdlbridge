entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(7 downto 0));
end top;
architecture rtl of top is
begin
  u1 : entity work.sub
    generic map (WIDTH => open)
    port map (clk => clk, d => din, q => dout);
end rtl;
