entity e is
  port (clk : in std_logic;
        q : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  process (clk)
    variable count : std_logic_vector(3 downto 0);
  begin
    if rising_edge(clk) then
      count := count + 1;
      q <= count;
    end if;
  end process;
end rtl;
