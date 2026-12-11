entity e is
  port (clk : in std_logic);
end e;
architecture rtl of e is
  shared variable counter : std_logic_vector(3 downto 0);
begin
  process (clk) is
  begin
    if rising_edge(clk) then
      counter := counter + 1;
    end if;
  end process;
end rtl;
