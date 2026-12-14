entity counter is
  port (Clk : in std_logic;
        Step : in std_logic_vector(3 downto 0);
        Value : out std_logic_vector(3 downto 0));
end counter;
architecture rtl of counter is
  signal Count : std_logic_vector(3 downto 0);
begin
  value <= COUNT;
  process (CLK)
  begin
    if rising_edge(clk) then
      count <= Count + step;
    end if;
  end process;
end rtl;
