entity e is end e;
architecture rtl of e is
begin
  u1 : entity work.sub
    generic map (WIDTH => 16)
    port map (clk, rst, d, q);
end rtl;
