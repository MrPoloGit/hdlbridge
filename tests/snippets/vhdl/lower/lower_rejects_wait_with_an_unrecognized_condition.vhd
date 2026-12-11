entity e is
  port (clk, go : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  process is
  begin
    wait until go = '1';
    y <= '1';
  end process;
end rtl;
