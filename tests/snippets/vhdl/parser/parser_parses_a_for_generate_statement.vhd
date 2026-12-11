entity e is end e;
architecture rtl of e is
begin
  gen1 : for i in 0 to 3 generate
    u1 : entity work.sub port map (clk => clk, d => mem(i));
  end generate gen1;
end rtl;
