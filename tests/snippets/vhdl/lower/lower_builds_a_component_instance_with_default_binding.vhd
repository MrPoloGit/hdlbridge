entity top is
  port (clk : in std_logic; din, dout : inout std_logic_vector(7 downto 0));
end top;
architecture rtl of top is
  component sub is
    generic (WIDTH : integer := 8);
    port (clk : in std_logic;
          d : in std_logic_vector(WIDTH - 1 downto 0);
          q : out std_logic_vector(WIDTH - 1 downto 0));
  end component sub;
begin
  u1 : component sub port map (clk => clk, d => din, q => dout);
end rtl;
