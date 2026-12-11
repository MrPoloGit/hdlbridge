entity e is end e;
architecture rtl of e is
begin
  u1 : entity work.sub port map (clk => clk, q => open);
end rtl;
