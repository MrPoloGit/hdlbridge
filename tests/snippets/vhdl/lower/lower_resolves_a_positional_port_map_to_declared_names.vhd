entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(15 downto 0));
end top;
architecture rtl of top is
begin
  u1 : entity work.sub port map (clk, din, dout);
end rtl;
