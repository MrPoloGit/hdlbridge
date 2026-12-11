entity e is end e;
architecture rtl of e is
begin
  u1 : entity work.sub
    port map (clk => clk, d => din, q => dout);
end rtl;
