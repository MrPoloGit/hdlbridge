entity e is end e;
architecture rtl of e is
begin
  gen1 : for i in 0 to 3 generate
    process (clk) is
    begin
    end process;
  end generate gen1;
end rtl;
