entity e is end e;
architecture rtl of e is
begin
  u1 : entity work.sub(rtl) port map (clk => clk);
end rtl;
