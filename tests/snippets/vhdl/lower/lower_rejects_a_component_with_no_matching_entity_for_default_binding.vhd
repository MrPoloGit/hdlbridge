entity top is
  port (clk : in std_logic; d, q : inout std_logic);
end top;
architecture rtl of top is
  component sub is
    port (clk : in std_logic; d : in std_logic; q : out std_logic);
  end component sub;
begin
  u1 : component sub port map (clk => clk, d => d, q => q);
end rtl;
